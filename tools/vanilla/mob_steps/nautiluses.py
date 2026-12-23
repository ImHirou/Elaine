# SPDX-License-Identifier: GPL-3.0-or-later
"""The nautilus and the zombie nautilus: `compare.py mob_probe -k nautilus`.

What one is made with; what a hand does to a wild one, a tame one and a young one, thing by thing; what it wears, by hand, from a
dispenser and off again, and what is heard of that in water and out of it; its screen; who sits on it - how it is turned, its dash, the
breath it gives -; its home; its charge, tick by tick, how whom it hits is thrown, who is hit of several, what ends it, and that a boat
keeps from it; the pufferfish; the lead; the sun. Whether a fish
tames one is drawn, and so are where one swims and when the sun lights it: of those it is said what every draw has in common.

(What carries a player is ticked with every loop of a server, frozen or not: of a ride it is compared what comes of it and in which
order, never in how many ticks.)"""
import struct

import mcproto as mc

PARTS = {"nautilus"}

KINDS = ("nautilus", "zombie_nautilus")
STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d}]'
QUICK = ',attributes:[{id:"minecraft:movement_speed",base:1d}]'
YOUNG = ",Age:-24000"
SADDLE = ',equipment:{saddle:{id:"minecraft:saddle",count:1}}'
BRAINS = mc.DEBUG_SUBSCRIPTION["kBrains"]
DASH = mc._constants("entities.hpp", "abstract_nautilus")["kDash"]
VARIANT = mc.ZOMBIE_NAUTILUS_DATA["kVariant"]
BABY = mc.AGEABLE_DATA["kBaby"]
FLAGS = mc.DATA["kSharedFlags"]
BREATH = mc.EFFECT["kBreathOfTheNautilus"]
ARMORS = ("Copper", "Iron", "Golden", "Diamond", "Netherite")
HEARD = {number: name for name, number in mc.SOUND.items() if ("Nautilus" in name and not name.endswith(("Ambient", "AmbientLand", "Swim")))
         or name in ("kItemSaddleUnequip", "kItemArmorEquipNautilus", "kItemArmorUnequipNautilus", "kItemLeadTied", "kItemLeadUntied")}
# The plot's basin: two blocks of water on the grass, in glass.
BASIN = (((0, 0, 2), (15, 2, 14), "glass"), ((1, 0, 3), (14, 1, 13), "water"))
WET, DRY = (7, 0, 8), (7, 0, 8)
SNEAKS = bytes([0x20])


def record(p) -> dict:
    out = []
    lock, a, b, w, at = p.lock, p.a, p.b, p.w, p.at
    ox, oy, oz = w((0, 0, 0))
    ID = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(p.name_b)))
    HIS = f",Owner:{ID}"
    OWNERS = {ID.replace(";", "; ").replace(",", ", "): "B", "[I; 9, 9, 9, 9]": "somebody else"}
    rode = [False]

    def begin(stands: tuple | None = None, *build, survives: bool = False) -> None:
        """The plot with this on it, by night; B off whatever it sat on, with nothing in its hand, and where a step wants it."""
        if rode[0]:
            lock.console(f"ride {p.name_b} dismount")
            rode[0] = False
        lock.console(f"gamemode creative {p.name_b}")
        lock.sync()
        p.away()
        p.clear_plot()
        for lo, hi, block in build:
            lock.console(f"fill {at(lo)} {at(hi)} minecraft:{block}")
        lock.console("time set 18000")
        lock.console("weather clear")
        lock.console("difficulty normal")
        lock.console(f"clear {p.name_b}")
        lock.console(f"effect clear {p.name_b}")
        lock.console(f"effect give {p.name_b} minecraft:instant_health 1 5")        # (whole: a step may take three points of it)
        if stands is None:
            lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        else:
            x, y, z = there(stands)
            lock.console(f"tp {p.name_b} {x!r} {y!r} {z!r} 0 0")
        b.select(0)
        if survives:
            lock.console(f"gamemode survival {p.name_b}")
        lock.sync()
        lock.run(2)
        forget()

    def forget() -> None:
        a.absorb()
        b.absorb()
        for bot in (a, b):
            del bot.sounds[:], bot.heard[:], bot.events[:], bot.effects[:], bot.thrown[:], bot.sat[:], bot.level_events[:]
        a.ran.clear()       # (an id comes again, on a server that hands out those of what is gone)

    def step(ticks: int = 1) -> None:
        lock.run(ticks)
        a.absorb()
        b.absorb()

    def there(place: tuple) -> tuple:
        x, y, z = w((int(place[0]), 0, int(place[2])))
        return x + 0.5, float(y) + place[1], z + 0.5

    def one(kind: str, place: tuple, more: str = "", speed: str = STILL) -> tuple:
        return p.summon_even(kind, *there(place), speed + more)

    def local(pos) -> tuple | None:
        return pos and (pos[0] - ox, pos[1] - oy, pos[2] - oz)

    def moved(tag: str) -> tuple | None:
        """Where it is and how fast. (Not how it is turned: it panics as well, and where to is drawn.)"""
        st = p.asked(tag)
        return st and (local(st["pos"]), tuple(st["vel"]), st["ground"])

    def heard() -> list:
        got = [HEARD[sound] for sound in a.sounds if sound in HEARD]
        del a.sounds[:]
        return got

    def whose(selector: str) -> str | None:
        owner = p.query(selector, "Owner")
        return OWNERS.get(owner, owner)

    def of(tag: str) -> str:
        return f"@e[tag={tag},limit=1]"

    def here(which: str) -> str:
        """The one of these that is on the plot: what was put out of the world takes its time to die there."""
        return f"@e[{which},x={ox - 1},y={oy - 3},z={oz - 1},dx=18,dy=12,dz=18,limit=1]"

    def thrown() -> list:
        """How fast B was made to go, each time it was told."""
        return [tuple(v) for who, v in b.thrown if who == b.entity_id]

    def tags(tag: str) -> dict:
        return {key: p.of_tag(tag, key) for key in ("Health", "InLove", "Sitting", "equipment", "drop_chances", "PersistenceRequired")}

    def memories(eid: int) -> dict:
        dump = a.values.get((eid, BRAINS)) or {}
        return {"activities": dump.get("activities"), **{key: text for key, _, text in (line.partition(": ") for line in dump.get("memories", []))}}

    def on_it(eid: int) -> bool | None:
        """Whether B sits on it, as A was told last; None: nothing was told of that."""
        told = [len(who) > 0 for vehicle, who in a.sat if vehicle == eid]
        rode[0] = rode[0] or True in told
        return told[-1] if told else None

    def holds(item: str | None) -> None:
        """...in its hand and nothing else on it, a survivor's as well."""
        lock.console(f"clear {p.name_b}")
        if item:
            lock.console(f"give {p.name_b} minecraft:{item}")
        lock.sync()

    def click(eid: int, sneaks: bool = False) -> None:
        if sneaks:
            b.c.send("player_input", SNEAKS)
        b.c.send("interact", mc.interact(eid, 0, sneaks))
        if sneaks:
            b.c.send("player_input", bytes([0]))
        lock.sync()
        a.absorb()
        b.absorb()

    def number(tag: str, attribute: str) -> float | None:
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"attribute @e[tag={tag},limit=1] minecraft:{attribute} get"))
        lock.sync()
        for name, data in a.log[mark:]:
            if name == "system_chat":
                said = mc.Reader(bytes.fromhex(data)).nbt()
                if isinstance(said, dict) and str(said.get("translate", "")).startswith("commands.attribute.value.get"):
                    return float(said["with"][-1])
        return None

    # ---------------------------------------------------------------- what one is
    for kind in KINDS:
        for name, more in (("grown", ""), ("young", YOUNG)):
            begin()
            eid, tag = one(kind, DRY, more + ",NoAI:1b", speed="")
            step()
            out.append((f"a {kind}, {name}", {
                **{key: number(tag, key) for key in ("max_health", "movement_speed", "attack_damage", "knockback_resistance", "follow_range", "armor",
                                                     "scale", "step_height")},
                **{key: p.of_tag(tag, key) for key in ("Health", "Air", "Sitting", "Owner", "Age", "Brain", "variant", "home_pos", "CanPickUpLoot")},
                "young": a.data.get(eid, {}).get(BABY, False)}))
    # As a command makes it, with no tag to say what it is: the time a pufferfish is let be, and its kind.
    for kind in KINDS:
        begin()
        lock.console("summon minecraft:%s %r %r %r" % (kind, *there(DRY)))
        lock.sync()
        a.absorb()
        it = here(f"type={kind}")
        brain = p.query(it, "Brain") or ""
        lets_be = int(brain.partition("value: ")[2].partition("}")[0] or -1)
        out.append((f"a {kind} by a command", {"lets a pufferfish be": 2400 <= lets_be <= 3600, "memories": brain.count("value"),
                                               "variant": p.query(it, "variant"), "persists": p.query(it, "PersistenceRequired")}))
    # On land it loses its breath, and a zombie does not. And what its brain is made to remember.
    for kind in KINDS:
        begin()
        eid, tag = one(kind, DRY)
        step(30)
        dump = a.values.get((eid, BRAINS)) or {}
        out.append((f"a {kind} on land", {"air after 30": p.of_tag(tag, "Air"), "activities": dump.get("activities"),
                                          "health": (dump.get("health"), dump.get("max_health")),
                                          "keys": [line.partition(": ")[0] for line in dump.get("memories", [])]}))

    # ---------------------------------------------------------------- a hand on it
    ANY = (None, "stick", "cod", "cooked_salmon", "pufferfish", "pufferfish_bucket", "tropical_fish_bucket", "cod[!food]", "seagrass", "saddle",
           "iron_nautilus_armor", "iron_horse_armor", "shears", "lead", "name_tag", "nautilus_spawn_egg", "zombie_nautilus_spawn_egg")
    DRESSED = HIS + ',equipment:{saddle:{id:"minecraft:saddle",count:1},body:{id:"minecraft:iron_nautilus_armor",count:1}}'
    for kind, state, more, items in (
            ("nautilus", "wild", "", ANY), ("nautilus", "his", HIS, ANY),
            ("nautilus", "his, hurt", HIS + ",Health:3f", ("cod", "cooked_salmon", "pufferfish_bucket", "cod[!food]", "saddle")),
            ("nautilus", "somebody else's", ",Owner:[I;9,9,9,9]", (None, "cod", "saddle", "shears")),
            ("nautilus", "wild and young", YOUNG, (None, "cod", "pufferfish", "saddle", "nautilus_spawn_egg")),
            ("nautilus", "his, young", HIS + YOUNG, (None, "cod", "saddle", "nautilus_spawn_egg")),
            ("nautilus", "his, dressed", DRESSED, (None, "shears", "golden_nautilus_armor", "saddle")),
            ("zombie_nautilus", "wild", "", (None, "cod", "pufferfish", "lead", "zombie_nautilus_spawn_egg")),
            ("zombie_nautilus", "his", HIS, (None, "cod", "saddle", "zombie_nautilus_spawn_egg")),
            ("zombie_nautilus", "his, hurt", HIS + ",Health:3f", ("cod",))):
        for item in items:
            begin((5, 0, 8), survives=True)
            eid, tag = one(kind, DRY, more)
            step()
            holds(item)
            forget()
            known = len(a.added)
            click(eid)
            answers = [event for who, event in a.events if who == eid]
            tried = any(event in (6, 7) for event in answers)       # (a try: whether it is his now is drawn)
            born = [other for other in a.added[known:] if a.mobs.get(other, (None,))[0] in (mc.ENTITY_TYPE["kNautilus"], mc.ENTITY_TYPE["kZombieNautilus"])]
            out.append((f"{item} on a {kind}, {state}", {
                **tags(tag), "answers": "a try" if tried else sorted(answers), "heard": heard(), "sits on it": on_it(eid),
                "owner": "drawn" if tried else whose(of(tag)), "age": p.of_tag(tag, "Age"), "in hand": p.query(p.name_b, "SelectedItem"),
                "young ones": [(a.data.get(other, {}).get(BABY), whose(here("tag=!mp,type=!player,type=!item"))) for other in born],
                "led": a.links.get(eid, 0) == b.entity_id, "fell": p.items_of(known)}))
    # Until it is his.
    for kind in KINDS:
        begin((5, 0, 8))
        eid, tag = one(kind, DRY)
        seen = set()
        for _ in range(64):
            p.use_on(eid, "kPufferfish")
            seen |= {event for who, event in a.events if who == eid}
            if 7 in seen:
                break
        out.append((f"a {kind} and pufferfish until it is his", {"answers are of": sorted(seen | {6}), "owner": whose(of(tag))}))

    # ---------------------------------------------------------------- what it wears
    for armor in ARMORS:
        begin((5, 0, 8))
        eid, tag = one("nautilus", DRY, HIS)
        step()
        forget()
        p.use_on(eid, f"k{armor}NautilusArmor")
        step()
        out.append((f"{armor.lower()} armor on a nautilus", {
            "heard": heard(), "equipment": p.of_tag(tag, "equipment"), "drop_chances": p.of_tag(tag, "drop_chances"),
            **{key: number(tag, key) for key in ("armor", "armor_toughness", "knockback_resistance")}}))
    for kind in KINDS:
        for where, build in (("in water", BASIN), ("on land", ())):
            begin((5, 0, 8), *build)
            eid, tag = one(kind, WET, HIS)
            step(3)
            forget()
            facts = {}
            for item in ("kSaddle", "kIronNautilusArmor", "kShears", "kShears"):
                p.use_on(eid, item)
                step()
                facts[f"{len(facts)}: {item}"] = [heard(), p.of_tag(tag, "equipment")]
            out.append((f"a {kind} dressed {where}", facts))
    for state, more in (("wild", ""), ("his", HIS), ("his, young", HIS + YOUNG)):
        for item in ("saddle", "iron_nautilus_armor", "iron_horse_armor"):
            begin()
            x, y, z = w((6, 0, 8))
            lock.console(f'setblock {x} {y} {z} minecraft:dispenser[facing=east]{{Items:[{{Slot:0b,id:"minecraft:{item}",count:1}}]}}')
            eid, tag = one("nautilus", DRY, more)
            step()
            forget()
            known = len(a.added)
            lock.console(f"setblock {x} {y} {z + 1} minecraft:redstone_block")
            step(6)
            out.append((f"a dispenser's {item} on a nautilus, {state}", {**tags(tag), "heard": heard(), "fell": p.items_of(known)}))

    # ---------------------------------------------------------------- its screen
    for state, more in (("wild", ""), ("his", HIS), ("his, young", HIS + YOUNG)):
        begin((5, 0, 8))
        eid, tag = one("nautilus", DRY, more)
        step()
        b.give(37, "kSaddle")
        b.give(38, "kDiamondNautilusArmor")
        b.give(39, "kIronHorseArmor")
        lock.sync()
        forget()
        mark = len(b.log)
        b.c.send("player_input", SNEAKS)
        b.c.send("interact", mc.interact(eid, 0, True))
        b.c.send("player_input", bytes([0]))
        lock.sync()
        a.absorb()
        opened = [mc.Reader(bytes.fromhex(data)) for name, data in b.log[mark:] if name == "mount_screen_open"]
        facts = {"opens": len(opened), "sits on it": on_it(eid)}
        if opened:
            window, columns, mount = opened[0].varint(), opened[0].varint(), opened[0].i32()
            for slot in (2 + 27 + 3, 2 + 27 + 1, 2 + 27 + 2):       # (each by a shift click)
                b.c.send("container_click", mc.varint(window) + mc.varint(0) + struct.pack(">hb", slot, 0) + mc.varint(1) + mc.varint(0)
                         + mc.hashed_stack(None))
            lock.sync()
            a.absorb()
            facts.update({"columns": columns, "its own": mount == eid, "heard": heard(), "equipment": p.of_tag(tag, "equipment"),
                          "drop_chances": p.of_tag(tag, "drop_chances")})
            b.absorb()
            mark = len(b.log)
            lock.console(f"kill @e[tag={tag}]")
            lock.run(2)
            facts["shuts"] = sum(1 for name, _ in b.log[mark:] if name == "container_close")
        out.append((f"the screen of a nautilus, {state}", facts))

    # ---------------------------------------------------------------- somebody on it
    for kind in KINDS:
        for where, build in (("in water", BASIN), ("on land", ())):
            # (One that nobody steers turns as it likes: it has no mind to, where that is compared.)
            for state, more, power in (("saddled", SADDLE, 90), ("saddled, no power", SADDLE, 0), ("bare", ",NoAI:1b", 90)):
                begin((5, 0, 8), *build)
                eid, tag = one(kind, WET, HIS + ",Rotation:[0f,0f]" + more)
                step(3)
                forget()
                click(eid)
                facts = {"sits on it": on_it(eid)}
                b.c.send("move_player_rot", struct.pack(">ffB", 90.0, 40.0, 0))
                for _ in range(20):         # (loops enough for it to be turned)
                    lock.sync()
                a.absorb()
                turned = p.asked(tag)
                facts["turned"] = turned and [round(v, 1) for v in turned["rot"]]
                b.c.send("player_command", mc.varint(0) + mc.varint(3) + mc.varint(power))      # START_RIDING_JUMP (of whom: nobody asks)
                seen = []
                for _ in range(60):         # (...and for its dash, which is over, and ready again)
                    lock.sync()
                    a.absorb()
                    seen.append(a.data.get(eid, {}).get(DASH, False))
                b.absorb()
                # (On land a nautilus dries out: when that hurts is a matter of its ticks, which are the server's loops here.)
                facts.update({"dashes": True in seen, "for ever": seen[-1], "heard": [name for name in heard() if "Hurt" not in name],
                              "breath": sorted({(amplifier, duration) for who, effect, amplifier, duration in b.effects
                                                if who == b.entity_id and effect == BREATH})})
                out.append((f"B on a {kind} {where}, {state}", facts))

    # ---------------------------------------------------------------- its home
    for state, more in (("wild", ""), ("his", HIS), ("his, saddled", HIS + SADDLE), ("his, young", HIS + YOUNG)):
        begin((2, 0, 22))       # (between the two ends of its way: all of it is ticked)
        eid, tag = one("nautilus", (2, 0, 2), more)
        x, y, z = there((2, 0, 2))
        facts = {}
        for name, away in (("there", 0), ("23 off", 23), ("24 off", 24), ("39 off", 39), ("40 off", 40), ("back", 0)):
            lock.console(f"tp @e[tag={tag}] {x!r} {y!r} {z + away!r}")
            step()
            place = p.of_tag(tag, "home_pos")
            facts[name] = [place and [int(v) - o for v, o in zip(place.strip("[I; ]").split(", "), (ox, oy, oz))], p.of_tag(tag, "home_radius")]
        out.append((f"the home of a nautilus, {state}", facts))

    # ---------------------------------------------------------------- its charge, tick by tick
    LETS_BE = ',Brain:{memories:{"minecraft:attack_target_cooldown":{value:100000}}}'
    for name, kind, more, speed, effects, start in (
            ("a nautilus", "nautilus", "", STILL, (), (11, 0.0, 8)), ("a zombie nautilus", "zombie_nautilus", "", STILL, (), (11, 0.0, 8)),
            ("a nautilus from above and aside", "nautilus", "", STILL, (), (10, 0.75, 11)), ("a nautilus as quick as one is", "nautilus", "", QUICK, (), None),
            ("a nautilus with speed II", "nautilus", "", STILL, ("speed infinite 1",), (11, 0.0, 8)),
            ("a nautilus with slowness I", "nautilus", "", STILL, ("slowness infinite 0",), (11, 0.0, 8)),
            ("a nautilus that is his", "nautilus", HIS, STILL, (), (11, 0.0, 8)), ("a young nautilus", "nautilus", YOUNG, STILL, (), (11, 0.0, 8))):
        def angered() -> tuple:
            """One that B has just hurt, both in the water."""
            begin((6, 0, 8), *BASIN, survives=True)
            lock.console(f"effect give {p.name_b} minecraft:water_breathing infinite 0 true")
            lock.console("gamerule minecraft:natural_health_regeneration false")
            made = one(kind, start or (11, 0.0, 8), more + LETS_BE, speed)
            for effect in effects:
                lock.console(f"effect give @e[tag={made[1]}] minecraft:{effect}")
            step(25)        # (its senses have looked by then)
            forget()
            lock.console(f"damage @e[tag={made[1]},limit=1] 1 minecraft:player_attack by {p.name_b}")
            lock.sync()
            return made

        eid, tag = angered()
        facts, hits = {}, None
        for tick in range(1, 25):
            step()
            if start is not None:       # (one that swims about starts from where it is)
                facts[f"tick {tick}"] = moved(tag)
            memory = memories(eid)
            if thrown():
                hits = tick
                break
        if hits and start is not None:
            # (Where they touch they push each other, and he is no part of what stands still between two steps: with every loop of the
            # server, of which there are as many as it is asked something. So of this tick only where it is - and how he is thrown by
            # ticks that follow one another at once, below.)
            facts[f"tick {hits}"] = facts[f"tick {hits}"][0]
        facts["hits"] = hits if start is not None else hits is not None
        facts["then"] = [memory["activities"], memory.get("attack_target") == "-", memory.get("charge_cooldown_ticks")]
        fast = [(x * x + z * z) ** 0.5 for x, _, z in thrown()]
        step(20)        # (a sensor sees that it was hurt within twenty: it panics as well)
        ran = a.ran.get(eid, set())     # (what else it is at, on its way somewhere, is drawn)
        facts.update({"angry": memory.get("angry_at") != "-", "heard": heard(), "B's health": b.health if hits else None,
                      "began": [name for name in ("AnimalPanic", "ChargeAttack") if any(name in line for line in ran)]})
        if start is None:
            facts["thrown"] = [1.1 < v < 1.2 for v in fast]       # (four fifths of 0.2 and 1.2, and the push)
        else:
            angered()
            step(24)
            facts["thrown"] = thrown()
        out.append((f"the charge of {name}", facts))
    WALL = (*BASIN, ((3, 0, 3), (6, 1, 13), "stone"), ((3, 2, 3), (6, 2, 13), "air"))
    for name, build, up in (("on land at B on land", (), 0.0), ("in water at B on a wall", WALL, 2.0)):
        begin((5, up, 8), *build, survives=True)
        eid, tag = one("nautilus", (9, 0, 8), LETS_BE)
        step(25)
        lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by {p.name_b}")
        lock.sync()
        facts = {}
        for tick in (1, 5, 40):
            step(tick)
            memory = memories(eid)
            facts[f"{tick} on"] = [memory["activities"], memory.get("attack_target") == "-", memory.get("angry_at") != "-"]
        out.append((f"no charge {name}", facts))
    # ---- who is in its way: of several the first that is found is hit, and where that is who sits on it nobody is; an armor stand is
    # somebody where mobs may grief. And what ends it: twelve blocks, whom it is after eleven off - but not that they are gone.
    PAIR = ',Passengers:[{id:"minecraft:drowned",NoAI:1b,Tags:["mp"]}]'
    # (Four deep: a nautilus rises while it waits, and the eyes of who sits on it are to stay under the lid - it hits nobody it does not see.)
    DEEP = (((0, 0, 2), (15, 4, 14), "glass"), ((1, 0, 3), (14, 3, 13), "water"))

    def hurt(tag: str, by: str, how: str = "player_attack") -> None:
        forget()
        lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:{how} by {by}")
        lock.sync()

    def goes(eid: int, tag: str, meanwhile=None, delay: int = 0) -> dict:
        """Tick by tick, until its charge is over: the time to its next runs. (Whom it is after is told as nobody here once they are gone,
        and by name there.) `meanwhile`: what is done so many ticks after it has found them - it begins with the next."""
        facts, found = {}, None
        for tick in range(1, 40):
            step()
            facts[f"tick {tick}"] = (moved(tag) or [None])[0]        # (how fast it is hangs on the loops between two steps once it touches B)
            memory = memories(eid)
            if found is None and memory.get("attack_target") != "-":
                found = tick
            if memory.get("charge_cooldown_ticks") != "-":
                break
            if meanwhile and found is not None and tick == found + delay:
                meanwhile()
                lock.sync()
        facts.update({"found": found, "ends": tick, "then": [memory["activities"], memory.get("charge_cooldown_ticks")], "heard": heard()})
        return facts

    def between(what: str) -> str | None:
        """A cow, or an armor stand, half way."""
        if what == "cow":
            return p.summon_even("cow", *there((9, 0, 8)), ",NoAI:1b")[1]
        x, y, z = there((9, 0, 8))
        lock.console(f'summon minecraft:armor_stand {x!r} {y!r} {z!r} {{Tags:["mp"]}}')
        return None

    for name, kind, more, what, first, rule in (
            ("a zombie nautilus with a drowned on it, a cow there before them", "zombie_nautilus", PAIR, "cow", True, "true"),
            ("a zombie nautilus with a drowned on it, a cow there after them", "zombie_nautilus", PAIR, "cow", False, "true"),
            ("a zombie nautilus, a cow there after it", "zombie_nautilus", "", "cow", False, "true"),
            ("a nautilus, an armor stand", "nautilus", "", "stand", True, "true"),
            ("a nautilus, an armor stand, no griefing", "nautilus", "", "stand", True, "false")):
        begin((6, 0, 8), *DEEP, survives=True)
        lock.console(f"effect give {p.name_b} minecraft:water_breathing infinite 0 true")
        lock.console(f"gamerule minecraft:mob_griefing {rule}")
        cow = between(what) if first else None
        eid, tag = one(kind, (12, 0.0, 8), more + LETS_BE)
        if not first:
            cow = between(what)
        step(25)
        hurt(tag, p.name_b)
        facts = goes(eid, tag)
        step(2)
        out.append((f"the way of {name}", {**facts, "the cow's health": cow and p.of_tag(cow, "Health"), "B's health": b.health}))
    lock.console("gamerule minecraft:mob_griefing true")

    LONG = (((-1, 0, 2), (16, 2, 14), "glass"), ((0, 0, 3), (15, 1, 13), "water"))
    for name, to in (("aside", (9, 0, 5)), ("far off", (1, 0, 8))):
        begin((9, 0, 8), *LONG, survives=True)
        lock.console(f"effect give {p.name_b} minecraft:water_breathing infinite 0 true")
        eid, tag = one("nautilus", (14, 0.0, 8), LETS_BE)
        step(25)
        hurt(tag, p.name_b)
        x, y, z = there(to)
        facts = goes(eid, tag, lambda: lock.console(f"tp {p.name_b} {x!r} {y!r} {z!r} 0 0"), 2)
        out.append((f"the way of a nautilus, B {name} meanwhile", {**facts, "B's health": b.health}))

    # (In peace a monster is gone with its next tick, wherever it is and whatever it does.)
    for name, delay in (("before it begins", 0), ("on its way", 3)):
        begin(None, *BASIN)
        husk = p.summon_even("husk", *there((6, 0, 8)), ",NoAI:1b")[1]
        cow = p.summon_even("cow", *there((4, 0, 8)), ",NoAI:1b")[1]
        eid, tag = one("nautilus", (11, 0.0, 8), LETS_BE)
        step(25)
        hurt(tag, of(husk), "mob_attack")
        facts = goes(eid, tag, lambda: lock.console("difficulty peaceful"), delay)
        out.append((f"the way of a nautilus, whom it is after gone {name}", {**facts, "gone": p.of_tag(husk, "Health") is None,
                                                                             "the cow's health": p.of_tag(cow, "Health")}))

    # ---- who sits in a boat is in no water, though their feet are lower than it stands
    begin(None, ((0, 0, 2), (15, 1, 14), "glass"), ((1, 0, 3), (14, 1, 13), "water"), survives=True)
    x, y, z = there((6, 2 - 1 / 9 - 0.65 * 0.5625, 8))
    lock.console(f'summon minecraft:oak_boat {x!r} {y!r} {z!r} {{Tags:["mp","boat"]}}')
    lock.console(f"ride {p.name_b} mount @e[tag=boat,limit=1,sort=nearest,x={x!r},y={y!r},z={z!r}]")
    lock.sync()
    eid, tag = one("nautilus", (11, 0.0, 8), LETS_BE)
    step(25)
    hurt(tag, p.name_b)
    facts = {"in the boat": []}
    for _ in range(12):
        step()
        facts["in the boat"].append(memories(eid).get("attack_target") == "-")
    facts["angry"] = memories(eid).get("angry_at") != "-"
    x, y, z = there((6, 0, 8))
    lock.console(f"tp {p.name_b} {x!r} {y!r} {z!r} 0 0")
    lock.sync()
    step(2)
    facts["in the water"] = memories(eid).get("attack_target") != "-"
    out.append(("a nautilus and B in a boat", facts))
    lock.console("gamerule minecraft:natural_health_regeneration true")

    # ---- a pufferfish, which it goes for every other time (each try sets the time anew); one that is somebody's lets it be
    for state, more in (("wild", ""), ("his", HIS)):
        for _ in range(24):
            begin(None, *BASIN)
            _, fish_tag = p.summon_even("pufferfish", *there((11, 0.5, 8)), ",NoAI:1b")
            eid, tag = one("nautilus", (7, 0.5, 8), more + ',Brain:{memories:{"minecraft:attack_target_cooldown":{value:25}}}')
            forget()
            step(40)
            went = "kEntityNautilusDash" in heard()
            lets_be = memories(eid).get("attack_target_cooldown") or "-"
            if went or state == "his":
                break
        out.append((f"a nautilus and a pufferfish, {state}", {"goes for it": went, "the fish lives": p.of_tag(fish_tag, "Health") is not None,
                                                              "begins anew": lets_be.isdigit() and 2300 < int(lets_be) <= 3600}))

    # ---- who holds a fish in water: it comes, and stops three and a half blocks from them (two and a half, a young one - which a zombie
    # nautilus is not, whatever its age says: canBeABaby)
    for kind in KINDS:
        for state, more in (("", ""), (", young", YOUNG)):
            for item in ("kCod", "kPufferfishBucket", "kSeagrass"):
                begin((3, 0, 8), *BASIN)
                eid, tag = one(kind, (10, 0.5, 8), more + LETS_BE)
                step(25)
                forget()
                b.give(36, item)
                b.select(0)
                # (It swims from here on: before that it might have gone to where nobody ten blocks off tempts it.)
                lock.console(f"attribute @e[tag={tag},limit=1] minecraft:movement_speed base set 1")
                lock.sync()
                nearest = 99.0          # (it swims to and fro)
                for _ in range(40):
                    step(5)
                    st = p.asked(tag)
                    nearest = min(nearest, sum((v - u) ** 2 for v, u in zip(st["pos"], there((3, 0, 8)))) ** 0.5)
                follows = any("FollowTemptation" in line for line in a.ran.get(eid, ()))
                facts = {"follows": follows, "near": follows and nearest < (2.5 if more and kind == "nautilus" else 3.5) + 0.5}
                b.give(36, None)
                lock.sync()
                step(25)
                facts["tempted still"] = memories(eid).get("tempting_player") != "-"
                out.append((f"a {kind}{state} and {item[1:]} in a hand", facts))

    # ---------------------------------------------------------------- the lead
    for name, kind, more in (("a nautilus", "nautilus", ""), ("a zombie nautilus", "zombie_nautilus", ""),
                             ("a zombie nautilus with a drowned on it", "zombie_nautilus", ',Passengers:[{id:"minecraft:drowned",NoAI:1b,Tags:["mp"]}]'),
                             ("a nautilus with a drowned on it", "nautilus", ',Passengers:[{id:"minecraft:drowned",NoAI:1b,Tags:["mp"]}]')):
        begin((5, 0, 8))
        eid, tag = one(kind, DRY, more + LETS_BE)
        step()
        facts = {}
        for when in ("calm", "angry"):
            if when == "angry":
                lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by {p.name_b}")
                lock.sync()
                step()
            p.use_on(eid, "kLead")
            facts[when] = a.links.get(eid, 0) == b.entity_id
            if facts[when]:
                p.use_on(eid, None)
        out.append((f"a lead on {name}", facts))

    # ---------------------------------------------------------------- what is heard of it as it is hurt and dies
    for kind, more in (("nautilus", ""), ("nautilus", YOUNG), ("zombie_nautilus", ""), ("zombie_nautilus", YOUNG)):
        for where, build in (("in water", BASIN), ("on land", ())):
            begin(None, *build)
            eid, tag = one(kind, WET, more + ",NoAI:1b")
            step(3)
            forget()
            lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:generic")
            lock.run(12)
            lock.console(f"damage @e[tag={tag},limit=1] 1000 minecraft:generic")
            step()
            out.append((f"a {kind}{more} hurt {where}", {"heard": heard()}))

    # ---------------------------------------------------------------- the sun (with a lid on the water: one that bobs out of it may burn)
    begin(None, ((9, 0, 4), (15, 3, 12), "glass"), ((10, 0, 5), (14, 2, 11), "water"))
    lock.console("time set 6000")
    lock.sync()
    made = {name: one("zombie_nautilus", place, more)[0] for name, place, more in (
        ("bare", (2, 0, 3), ""), ("in armor", (2, 0, 7), ',equipment:{body:{id:"minecraft:iron_nautilus_armor",count:1}}'),
        ("with something on its head", (2, 0, 11), ',equipment:{head:{id:"minecraft:iron_helmet",count:1}}'), ("in water", (12, 0.5, 8), ""))}
    lit = set()
    for _ in range(30):
        step(20)
        lit |= {name for name, eid in made.items() if a.data.get(eid, {}).get(FLAGS, 0) & 1}
    out.append(("zombie nautiluses at noon", {"burn": sorted(lit)}))
    # ...and which kind an egg makes of one, that says so
    begin((5, 0, 8))
    known = set(a.mobs)
    b.give(36, "kZombieNautilusSpawnEgg", 1, {"kZombieNautilusVariant": mc.varint(1)})
    lock.sync()
    b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*w((7, -1, 8))) + mc.varint(1) + struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(1))
    lock.sync()
    a.absorb()
    hatched = [eid for eid in a.mobs if eid not in known and a.mobs[eid][0] == mc.ENTITY_TYPE["kZombieNautilus"]]
    out.append(("an egg that names its kind", {"made": len(hatched), "variant": p.query(here("type=zombie_nautilus"), "variant"),
                                               "shown": [a.data.get(eid, {}).get(VARIANT) for eid in hatched]}))

    # ---------------------------------------------------------------- two in love
    # (There 60 to 109 ticks after they found each other - in that very tick, if they are within three blocks of each other just then.)
    begin(None, *BASIN)
    pair = [one("nautilus", place, HIS + ",InLove:600") for place in ((6, 0.5, 8), (8, 0.5, 8))]
    known = len(a.added)
    born: list = []
    for _ in range(14):
        step(10)
        born = [eid for eid in a.added[known:] if eid in a.mobs and a.mobs[eid][0] == mc.ENTITY_TYPE["kNautilus"]]
        if born:
            break
    out.append(("two nautiluses in love", {"young ones": len(born), "small": [a.data.get(eid, {}).get(BABY) for eid in born],
                                           "owner": whose(here("type=nautilus,tag=!mp")),
                                           "the two rest": all(int(p.of_tag(tag, "Age") or 0) > 5980 for _, tag in pair)}))

    begin()
    lock.console(f"gamemode creative {p.name_b}")
    lock.console("time set 1000")
    lock.console("difficulty peaceful")
    lock.sync()
    return {"nautilus": out}
