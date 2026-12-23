# SPDX-License-Identifier: GPL-3.0-or-later
"""Raids and patrols: `compare.py mob_probe -k raids`, and `-k a_raid`.

  raids   a bell that is rung with a raider so far from it: the tick it hums in, who glows, from which tick on and for how long; a patrol's
          leader and who follows it, tick by tick, where it tells that one to go, one that patrols alone, one that is where it was going; a
          patrol that sees B: that it stands, what whom it told does, and what it does when B comes nearer; what a leader has on its head
          and by what chance it drops it, as a command makes one; whether a captain leaves an ominous bottle.
  a_raid  a village - a bed and a villager who takes it, so this one wants a server whose villagers think - and a raid that B's bad omen
          brings there, on easy: the bar, the ticks to each wave, who comes, who leads, the horn, what the bar says while they fall; that it
          is won, what B has of that, when the bar goes. One that A and B leave for a hundred ticks before its first wave: that it has waited
          for them; and that peace ends it. Then another one: when the next wave comes where all of the first are put out of its reach; and its
          villager dies: that it is lost, what its raiders do then, when that is over.

What is drawn is not compared: how many more than its share a wave has, where it comes from (what is said of both is what they may be), when a patrol
sees B, what a patrol's next target is. A player's effects run in a game that stands, too: of an omen only what became of it is a step."""
import re
import struct

import mcproto as mc

PARTS = {"raids", "a_raid"}

GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
CELEBRATES = mc._constants("entities.hpp", "raider")["kIsCelebrating"]
STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
HEAD = mc.EQUIPMENT_SLOT["kHead"]
SOUTH = 3
# Raid.getOminousBannerInstance, written out.
BANNER = ('{id:"minecraft:white_banner",count:1,components:{"minecraft:banner_patterns":['
          + ",".join(f'{{pattern:"minecraft:{pattern}",color:"{color}"}}' for pattern, color in (
              ("rhombus", "cyan"), ("stripe_bottom", "light_gray"), ("stripe_center", "gray"), ("border", "light_gray"),
              ("stripe_middle", "black"), ("half_horizontal", "light_gray"), ("circle", "light_gray"), ("border", "black")))
          + '],"minecraft:tooltip_display":{hidden_components:["minecraft:banner_patterns"]},'
            '"minecraft:item_name":{translate:"block.minecraft.ominous_banner"},"minecraft:rarity":"uncommon"}}')


def record(p) -> dict:
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    rows: dict[str, list] = {"raids": [], "a_raid": []}
    wants = lambda part: not p.only & PARTS or part in p.only       # noqa: E731
    b.logged = b.logged | {"boss_event", "remove_mob_effect"}
    bars: dict = {}         # the bars on B's screen, by UUID
    ended: list = []        # the effects B was told it has no more
    seq = [8100]

    def take_in() -> None:
        """What was read since the last call - and of B what the probe's own absorb() has no use for."""
        for name, data in b.log:
            r = mc.Reader(bytes.fromhex(data))
            if name == "remove_mob_effect":
                r.varint()
                ended.append(r.varint())
            elif name == "boss_event":
                bar, op = r.uuid(), r.varint()
                if op == 1:
                    bars.pop(bar, None)
                    continue
                one = bars.setdefault(bar, {})
                if op in (0, 3):
                    one["name"] = r.nbt()
                if op in (0, 2):
                    one["progress"] = round(r.f32(), 5)
                if op in (0, 4):
                    one["style"] = (r.varint(), r.varint())
                if op in (0, 5):
                    one["flags"] = r.u8()
        a.absorb()
        b.absorb()

    def step(ticks: int) -> None:
        for _ in range(ticks):
            lock.run(1)
            take_in()

    def wait(what, ticks: int) -> int | None:
        """The tick - of at most so many - in which `what` is so; None: it never was."""
        for tick in range(1, ticks + 1):
            step(1)
            if what():
                return tick
        return None

    def begin(bx: float = 3, mode: str = "creative", difficulty: str = "normal") -> None:
        take_in()
        lock.console("kill @e[type=#minecraft:raiders]")    # (what goes out of the world lives a while: no other is about)
        p.away()
        p.clear_plot()
        lock.console("time set 18000")
        lock.console(f"difficulty {difficulty}")
        lock.console(f"gamemode {mode} {p.name_b}")
        lock.console(f"effect clear {p.name_b}")
        px, py, pz = w((0, 0, 8))
        lock.console(f"tp {p.name_b} {px + bx + 0.5!r} {py} {pz + 0.5!r}")
        if mode == "survival":      # (whole and fed again)
            lock.console(f"effect give {p.name_b} minecraft:instant_health 1 20 true")
            lock.console(f"effect give {p.name_b} minecraft:saturation 1 20 true")
        b.give(36, None)
        b.select(0)
        lock.sync()
        step(22)

    def summon(kind: str, dx: float, more: str = "", dz: float = 0.0, up: float = 0.0) -> tuple:
        """One that stands so far from the middle of block 8 0 8 of the plot."""
        x, y, z = w((8, 0, 8))
        return p.summon_even(kind, x + 0.5 + dx, y + up, z + 0.5 + dz, more)

    def runs(eid: int) -> set:
        return {name for _, active, name in a.values.get((eid, GOALS)) or [] if active}

    def ints(text: str | None) -> list | None:
        return text and [int(v) for v in re.findall(r"-?\d+", text)]

    def count(kind: str, says: str = "{}") -> int:
        """How many of a kind are saved with what `says` says: as many as a /swing finds."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"swing @e[type={kind},nbt={says}]"))
        lock.sync()
        for name, data in a.log[mark:]:
            if name != "system_chat":
                continue
            said = mc.Reader(bytes.fromhex(data)).nbt()
            if isinstance(said, dict) and str(said.get("translate", "")).startswith("commands.swing.success"):
                return int(said["with"][0]) if said["translate"].endswith(".multiple") else 1
            if "argument.entity.notfound.entity" in str(said):
                return 0
        return -1

    if wants("raids"):
        out = rows["raids"]
        # ---- a bell, and raiders so far over it (from the middle of its block, which is half a block up; they hang there)
        HANGS = ",NoAI:1b,NoGravity:1b"
        for name, heights in (("within 32 blocks", (31.9, 47.9, 48.1)), ("beyond 32", (32.1, 40.0)), ("nobody", ())):
            begin(6)
            lock.console(f"setblock {at((8, 0, 8))} minecraft:bell[attachment=floor,facing=north]")
            hang = [summon("vindicator" if i % 2 == 0 else "pillager", 0.0, HANGS, up=high + 0.5)[1] for i, high in enumerate(heights)]
            hang.append(summon("cow", 2.0, ",NoAI:1b")[1])
            step(1)
            seq[0] += 1
            b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*w((8, 0, 8))) + mc.varint(SOUTH) + struct.pack(">fff", 0.5, 0.5, 1.0)
                     + bytes(2) + mc.varint(seq[0]))
            lock.sync()
            take_in()
            heard = len(a.sounds)
            facts: dict = {"hums in tick": []}
            for tick in range(1, 108):      # (the ring is an event of the first)
                step(1)
                if mc.SOUND["kBlockBellResonate"] in a.sounds[heard:]:
                    facts["hums in tick"].append(tick)
                heard = len(a.sounds)
                if 43 <= tick <= 46 or tick >= 103:
                    facts[f"who glows in tick {tick}, for how long"] = [p.of_tag(tag, "active_effects[0].duration") for tag in hang]
            out.append((f"a bell, {name}", facts))

        # ---- a patrol on its way. (OnGround: one that finds no way, as one in the air does, does not look for one for ten seconds.)
        begin(1)
        ox, oy, oz = w((0, 0, 0))
        way = f"patrol_target:[I;{ox + 42},{oy},{oz + 8}]"
        _, lead = summon("vindicator", -6.0, f",OnGround:1b,Patrolling:1b,PatrolLeader:1b,{way}")
        _, follows = summon("vindicator", -6.0, ",OnGround:1b,Patrolling:1b", dz=4.0)
        facts = {}
        for tick in range(4, 61, 4):
            step(4)
            facts[f"tick {tick:02}"] = [p.of_tag(tag, "Pos") for tag in (lead, follows)]
        facts["it tells"] = ints(p.of_tag(follows, "patrol_target"))
        facts["they patrol"] = [p.of_tag(tag, "Patrolling") for tag in (lead, follows)]
        out.append(("a patrol on its way", facts))
        begin(1)
        _, alone = summon("vindicator", -6.0, f",OnGround:1b,Patrolling:1b,PatrolLeader:1b,{way}")
        step(4)
        out.append(("one that patrols alone", {"patrols": p.of_tag(alone, "Patrolling"), "leads": p.of_tag(alone, "PatrolLeader")}))
        begin(1)
        there = [ox + 5, oy, oz + 8]
        _, lead = summon("vindicator", -6.0, STILL + f",OnGround:1b,Patrolling:1b,PatrolLeader:1b,patrol_target:[I;{there[0]},{there[1]},{there[2]}]")
        summon("vindicator", -6.0, STILL + ",OnGround:1b,Patrolling:1b", dz=4.0)
        step(4)
        now = ints(p.of_tag(lead, "patrol_target")) or there
        out.append(("one that is where it was going", {
            "goes elsewhere": now != there, "as high": now[1] == oy, "within": all(-500 <= v - o < 500 for v, o in ((now[0], ox + 2), (now[2], oz + 8)))}))

        # ---- one that patrols and sees B, eleven blocks and a half off; and one behind it, which does not
        begin(-3.5, "survival")
        eid, first = summon("vindicator", 0.0, ",OnGround:1b,Patrolling:1b" + STILL)
        other, _ = summon("vindicator", 5.5, ",OnGround:1b" + STILL)
        facts = {"stands before B": wait(lambda: "HoldGroundAttackGoal" in runs(eid), 300) is not None}
        facts["who was told goes"] = wait(lambda: "MeleeAttackGoal" in runs(other), 40) is not None
        lock.console(f"attribute @e[tag={first},limit=1] minecraft:movement_speed base set 0.35")
        lock.sync()
        stood = p.of_tag(first, "Pos")
        step(40)
        facts["after forty ticks"] = {"where it stood": p.of_tag(first, "Pos") == stood, "attacks": "MeleeAttackGoal" in runs(eid)}
        bx, by, bz = w((8, 0, 8))
        lock.console(f"tp {p.name_b} {bx - 8.5!r} {by} {bz + 0.5!r}")
        lock.sync()
        facts["B comes to within ten: it attacks"] = wait(lambda: "MeleeAttackGoal" in runs(eid), 40) is not None
        out.append(("a patrol sees B", facts))

        # ---- who leads, as a command makes one (six in a hundred): what it has on, and by what chance it leaves that
        begin(1)
        x, y, z = w((8, 0, 8))
        one, facts = "@e[type=vindicator,nbt={PatrolLeader:1b},limit=1]", {}
        for _ in range(400):
            lock.console(f"summon minecraft:vindicator {x + 0.5!r} {y} {z + 0.5!r}")
            lock.sync()
            if p.query(one, "PatrolLeader") is not None:
                break
            lock.console("tp @e[type=vindicator] %d -300 %d" % (ox, oz))
            step(1)
        # (A compound's keys come in another order on either server.)
        facts["its head"] = sorted(re.findall(r'[\w:.]+', p.query(one, "equipment.head") or ""))
        facts["drops it by"] = p.query(one, "drop_chances.head")
        facts["patrols"] = p.query(one, "Patrolling")
        out.append(("a leader that a command makes", facts))

        # ---- a captain leaves a bottle: one that leads and has the banner on
        for name, says, wears in (("that leads, with the banner", "1b", BANNER), ("that does not lead", "0b", BANNER),
                                  ("with a banner that is only white", "1b", '{id:"minecraft:white_banner",count:1}')):
            begin(1)
            known = len(a.added)
            _, tag = summon("pillager", 0.0, STILL + f",PatrolLeader:{says},equipment:{{head:{wears}}},drop_chances:{{head:0f}}")
            lock.console(f"kill @e[tag={tag}]")
            lock.sync()
            step(2)
            out.append((f"a pillager {name} dies", {"leaves": [item for item in p.items_of(known) if item == "kOminousBottle"]}))
        begin(1)

    if wants("a_raid"):
        out = rows["a_raid"]
        BAD, OMEN, HERO = (mc.EFFECT[k] for k in ("kBadOmen", "kRaidOmen", "kHeroOfTheVillage"))
        RAIDERS = ("vindicator", "evoker", "pillager", "witch", "ravager")

        def bar() -> dict | None:
            """B's bar as it is now. (A copy: what it is told later is not what a step saw.)"""
            one = next(iter(bars.values()), None)
            return one and dict(one)

        def village() -> bool:
            """A bed in the plot, and a villager whom nothing hurts: whether it took the bed."""
            lock.console(f"setblock {at((8, 0, 8))} minecraft:red_bed[facing=north,part=head]")
            lock.console(f"setblock {at((8, 0, 9))} minecraft:red_bed[facing=north,part=foot]")
            _, tag = summon("villager", 0.0, ",Invulnerable:1b", dz=3.0)
            return wait(lambda: p.of_tag(tag, 'Brain.memories."minecraft:home"') is not None, 400) is not None

        def brings_a_raid() -> dict:
            """B drinks; what came of it, up to the tick before the raid's first. (An omen's thirty seconds are one here: where it came
            of is the player's, and stays.)"""
            del ended[:]
            had = len(b.effects)
            lock.console(f"effect give {p.name_b} minecraft:bad_omen 100 0")
            for _ in range(4):
                lock.sync()
                take_in()
            facts = {"raid omen": [(level, ticks) for _, effect, level, ticks in b.effects[had:] if effect == OMEN][:1], "bad omen is over": BAD in ended}
            lock.console(f"effect clear {p.name_b} minecraft:raid_omen")
            lock.sync()
            take_in()
            del ended[:]
            lock.console(f"effect give {p.name_b} minecraft:raid_omen 1 0")
            for _ in range(60):
                lock.sync()
                take_in()
                if OMEN in ended:
                    break
            return facts

        def comes(wave: int, least: dict) -> dict:
            """The next wave: when, and who; at least these, and of a vindicator and a pillager one more at most."""
            heard = len(b.heard)
            step(290)
            facts = {"none before tick 290": count("#minecraft:raiders") == 0, "comes in tick": 290 + (wait(lambda: count("#minecraft:raiders") > 0, 40) or 0)}
            there = {kind: count(kind) for kind in RAIDERS}
            facts["who"] = {kind: 0 <= n - least.get(kind, 0) <= (1 if kind in ("vindicator", "pillager") else 0) for kind, n in there.items()}
            facts["of the raid"] = count("#minecraft:raiders", f"{{Wave:{wave},CanJoinRaid:1b}}") == sum(there.values())
            facts["lead"] = count("#minecraft:raiders", '{PatrolLeader:1b,equipment:{head:{id:"minecraft:white_banner"}}}')
            horns = [sound for sound in b.heard[heard:] if sound[0] == mc.SOUND["kEventRaidHorn"]]
            facts["horns"] = [(source, round(volume, 3), round(pitch, 3)) for _, source, _, volume, pitch in horns]
            facts["heard from"] = [round(((px - b.pos[0]) ** 2 + (pz - b.pos[2]) ** 2) ** 0.5) for _, _, (px, _, pz), _, _ in horns]
            facts["bar"] = bar()
            return facts

        def fall(facts: dict) -> None:
            """B kills them, one by one."""
            for _ in range(40):
                left = count("#minecraft:raiders")
                if left == 2:
                    step(20)
                    facts["bar of two"] = (bar() or {}).get("name")
                if left <= 0:
                    break
                lock.console(f"damage @e[type=#minecraft:raiders,limit=1] 1000 minecraft:player_attack by {p.name_b}")
                lock.sync()
                take_in()
            facts["bar when they are dead"] = (bar() or {}).get("progress")

        begin(3, difficulty="easy")
        if not village():
            out.append(("a villager takes its bed", {"it does": False}))
        else:
            out.append(("B's bad omen, in a village", brings_a_raid()))
            step(1)
            out.append(("a raid's first tick", {"bar": bar()}))
            # One tick of the three hundred is over. On easy there are three waves; when the last of one is dead the next is three hundred
            # ticks from the tick that sees it.
            for wave, least in ((1, {"pillager": 4}), (2, {"vindicator": 2, "pillager": 3}), (3, {"pillager": 3, "ravager": 1})):
                facts = comes(wave, least)
                fall(facts)
                out.append((f"wave {wave}", facts))
            had = len(b.effects)
            hero = lambda: [(level, ticks) for _, effect, level, ticks in b.effects[had:] if effect == HERO]        # noqa: E731
            facts = {"won in tick": wait(lambda: bool(hero()), 60), "B is a hero": hero()}
            step(20)
            facts["bar"] = bar()
            facts["bar goes after"] = wait(lambda: not bars, 620)
            out.append(("a raid is won", facts))

            # (When its chunk is nobody's any more is not a tick that is known: a server lets go of it beside its ticks. So: a few, of a hundred.)
            def all_go(dx: int) -> None:
                for bot in (a, b):
                    lock.console(f"tp {bot.name} {bot.pos[0] + dx!r} {bot.pos[1]!r} {bot.pos[2]!r}")
                lock.sync()
                for bot in (a, b):
                    lock.chunks(bot)
                take_in()

            brings_a_raid()
            step(1)
            facts, was = {}, bar()["progress"]
            all_go(1000)
            step(100)
            facts["bar while they are away"] = bar()
            all_go(-1000)
            step(20)
            facts["it has counted a few"] = 20 <= round(((bar() or {"progress": 9})["progress"] - was) * 300) <= 60
            lock.console("difficulty peaceful")
            lock.sync()
            step(1)
            facts["bar in peace"] = bar()
            lock.console("difficulty easy")
            lock.sync()
            out.append(("a raid is left alone, and ended by peace", facts))

            brings_a_raid()
            step(1)
            facts = comes(1, {"pillager": 4})
            # All of them are out of its reach: it looks for them once a second, and as it finds nobody the next wave comes, there and then.
            x, y, z = w((8, 0, 8))
            lock.console(f"tp @e[type=#minecraft:raiders] {x + 200.5!r} {y} {z + 0.5!r}")
            lock.sync()
            facts = {"wave": facts["comes in tick"], "the next": wait(lambda: count("#minecraft:raiders", "{Wave:2,CanJoinRaid:1b}") > 0, 40), "bar": bar()}
            out.append(("a wave is out of reach", facts))
            lock.console("kill @e[type=villager]")      # (and its bed is nobody's; with nobody to go for, they celebrate)
            lock.sync()
            step(1)
            facts = {"bar then": bar()}
            step(20)
            facts["bar"] = bar()
            celebrate = lambda: [bool(a.data.get(eid, {}).get(CELEBRATES)) for eid in (e for e, (kind, _) in a.mobs.items()     # noqa: E731
                                 if kind == mc.ENTITY_TYPE["kPillager"])]
            # (Who was on its way to a bed goes there first.)
            took = wait(lambda: bool(celebrate()) and all(celebrate()), 300)
            facts["they celebrate"] = took is not None
            facts["bar goes after"] = (took or 300) + (wait(lambda: not bars, 620) or 0)
            step(4)
            facts["they celebrate then"] = any(celebrate())
            facts["of a raid"] = p.query("@e[type=pillager,limit=1]", "RaidId")
            facts["are there"] = count("pillager") >= 3
            out.append(("a raid is lost", facts))
        begin(1)
    lock.console("time set 1000")
    lock.console("difficulty peaceful")
    lock.sync()
    return rows
