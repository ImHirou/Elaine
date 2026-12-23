# SPDX-License-Identifier: GPL-3.0-or-later
"""A copper golem, step by step: what a tag makes of it, what it takes out of a copper chest and where it puts it - in which ticks, from
where, what is heard and what is in the chests then -, how it goes green, what a hand and a bolt do to it, and how one is built.
Its brain is one that was read of a tag, but where a step says otherwise: such a one is off at once. A step begins with a chest it
wants, so that it does not stroll first, which is drawn."""
import mcproto as mc

PARTS = {"copper_golem"}

GOLEM = mc._constants("entities.hpp", "copper_golem")
STATES, GREEN = ("idle", "gets", "gets nothing", "drops", "drops nothing"), ("unaffected", "exposed", "weathered", "oxidized")
READY = "Brain:{memories:{}}"
BRAINS = mc.DEBUG_SUBSCRIPTION["kBrains"]


def text_of(component) -> str:
    if isinstance(component, str):
        return component
    return str(component.get("text", "")) + "".join(text_of(part) for part in component.get("extra", []))


def record(p) -> dict:
    a, b, lock, w, at = p.a, p.b, p.lock, p.w, p.at
    out = []
    names = {v: k for k, v in mc.SOUND_IDS.items() if k.startswith(("entity.copper_golem", "block.copper_chest", "block.chest.", "item.axe.scrape", "item.honeycomb"))
             and not k.endswith(".step")}
    items = {v: k for k, v in mc.ITEM.items()}

    def step(ticks: int = 1) -> None:
        for _ in range(ticks):
            lock.run(1)
            a.absorb()
            b.absorb()

    def begin(stands: tuple | None = None) -> None:
        """A plot with nothing on it, by night, and B with nothing in its hands: at `stands`, or beside the plot."""
        p.away()
        p.clear_plot()
        p.away()            # (what lay in the chests)
        lock.console("time set 18000")
        lock.console("weather clear")
        lock.console(f"gamemode creative {p.name_b}")
        lock.console(f"clear {p.name_b}")
        if stands is None:
            lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        else:
            x, y, z = w(stands)
            lock.console(f"tp {p.name_b} {x + 0.5!r} {y} {z + 0.5!r} -90 0")
        lock.sync()
        step(2)
        forget()

    def forget() -> None:
        for told_of in (a.sounds, a.heard, a.voices, a.level_events):
            del told_of[:]

    def block(place: tuple, what: str) -> None:
        lock.console(f"setblock {at(place)} minecraft:{what}")

    def made(place: tuple, more: str = "") -> tuple:
        """A golem in the middle of a cell: its id, and a tag of its own."""
        p.summoned[0] += 1
        tag = f"mw{p.summoned[0]}"
        x, y, z = w(place)
        known = len(a.added)
        lock.console(f'summon minecraft:copper_golem {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp","{tag}"]{"," if more else ""}{more}}}')
        lock.sync()
        a.absorb()
        (eid,) = p.new_of("kCopperGolem", known)
        return eid, tag

    def chest(place: tuple) -> str | None:
        """What `/data get block` says is in it."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"data get block {at(place)} Items"))
        lock.sync()
        for kind, data in a.log[mark:]:
            if kind == "system_chat":
                said = mc.Reader(bytes.fromhex(data)).nbt()
                if isinstance(said, dict) and said.get("translate") == "commands.data.block.query":
                    return text_of(said["with"][-1])
        return None

    def shows(eid: int) -> dict:
        data = a.data.get(eid, {})
        held = (a.worn.get(eid) or {}).get(0)
        return {"is": STATES[data.get(GOLEM["kCopperGolemState"], 0)], "green": GREEN[data.get(GOLEM["kWeatherState"], 0)],
                "holds": (items.get(held[0]), held[1]) if held and held[0] else None}

    def heard() -> list:
        """The golem's, the chests' and the hand's - but not its steps."""
        got = [names[sound] for sound in a.sounds if sound in names]
        del a.sounds[:]
        return got

    def tags(tag: str, *keys: str) -> dict:
        return {key: p.of_tag(tag, key) for key in keys or ("weather_state", "PersistenceRequired", "equipment")}

    def due(tag: str) -> str:
        """next_weather_age, which is drawn: what kind of a number it is."""
        when = int((p.of_tag(tag, "next_weather_age") or "0").rstrip("L"))
        return str(when) if when < 100 else "to come"

    def wait(what, ticks: int) -> int | None:
        for tick in range(1, ticks + 1):
            step()
            if what():
                return tick
        return None

    def works(eid: int, tag: str, *chests: tuple) -> dict:
        """It gets there, and is through: the ticks, where it stands, and what became of the chests."""
        idle = lambda: shows(eid)["is"] == "idle"
        came = wait(lambda: not idle(), 200)
        facts = {"at it in": came, "shows": shows(eid), "stands": tuple((p.asked(tag) or {}).get("pos", ())), "heard as it comes": heard()}
        facts["through in"] = wait(idle, 80)
        step()
        return {**facts, "then": shows(eid), "heard": heard(), "in the chests": [chest(c) for c in chests]}

    # ---- a tag: what is read of it, and what one is that has none
    begin()
    for name, more in (("none", ""), ("a brain with nothing in it", READY), ("waxed", "next_weather_age:-2L"),
                       ("a stage there is none of", 'weather_state:"rusty",next_weather_age:"soon"'), ("oxidized", 'weather_state:"oxidized",next_weather_age:0L'),
                       ("it stays", "PersistenceRequired:1b")):
        eid, tag = made((4, 0, 4), "NoAI:1b" + ("," + more if more else ""))
        out.append((f"a tag: {name}", {**shows(eid), **tags(tag), "due": due(tag), "heard": heard()}))
        p.away()

    # ---- chests
    stone = lambda slot, count, item="stone": f'{{Slot:{slot}b,id:"minecraft:{item}",count:{count}}}'
    begin()
    block((9, 0, 4), f"copper_chest[facing=west]{{Items:[{stone(3, 20)},{stone(9, 2, 'dirt')}]}}")
    block((9, 0, 10), f"chest[facing=west]{{Items:[{stone(0, 60)},{stone(1, 1, 'dirt')}]}}")
    step(2)
    forget()
    eid, tag = made((4, 0, 4), READY)
    out.append(("it takes sixteen out of a copper chest", works(eid, tag, (9, 0, 4))))
    out.append(("...and puts them where there is some of it", works(eid, tag, (9, 0, 10))))
    out.append(("...and comes back for the rest", works(eid, tag, (9, 0, 4))))

    begin()
    block((8, 0, 4), f"trapped_chest{{Items:[{stone(0, 1)}]}}")
    block((8, 0, 9), "chest")
    block((6, 0, 7), "copper_chest")
    step(2)
    forget()
    eid, tag = made((4, 0, 4), READY + ',equipment:{mainhand:{id:"minecraft:dirt",count:5}}')
    out.append(("none of it there: it shakes its head", works(eid, tag, (8, 0, 4))))
    out.append(("...and an empty one will do", works(eid, tag, (8, 0, 9))))
    out.append(("nothing in the copper chest", works(eid, tag, (6, 0, 7))))

    for name, first, second in (("left", (9, 0, 4), (10, 0, 4)), ("right", (10, 0, 4), (9, 0, 4))):
        begin()
        block((9, 0, 4), f"chest[facing=north]{{Items:[{stone(0, 64)}]}}")
        block((10, 0, 4), f"chest[facing=north,type=right]{{Items:[{stone(26, 60)}]}}")
        step(2)
        forget()
        eid, tag = made((5 if name == "left" else 14, 0, 4), READY + ',equipment:{mainhand:{id:"minecraft:stone",count:9}}')
        out.append((f"a double chest, by its {name} half", works(eid, tag, first, second)))
        step(6)
        out.append((f"...whose lids come down behind it ({name})", {"heard": heard()}))

    for name, build in (("a lock", [((8, 0, 4), f'copper_chest{{Items:[{stone(0, 9)}],lock:{{items:"minecraft:stick"}}}}')]),
                        ("a lock that asks nothing", [((8, 0, 4), f"copper_chest{{Items:[{stone(0, 9)}],lock:{{}}}}")]),
                        ("a block on its lid", [((8, 0, 4), f"copper_chest{{Items:[{stone(0, 9)}]}}"), ((8, 1, 4), "stone")]),
                        ("glass on its lid", [((8, 0, 4), f"copper_chest{{Items:[{stone(0, 9)}]}}"), ((8, 1, 4), "glass")])):
        begin()
        for place, what in build:
            block(place, what)
        step(2)
        forget()
        eid, tag = made((4, 0, 4), READY)
        came = wait(lambda: shows(eid)["is"] != "idle", 60)
        out.append((f"a chest with {name}", {"at it in": came, "shows": shows(eid), "heard": heard()}))

    # ---- hurt at its work
    begin()
    block((8, 0, 4), f"copper_chest{{Items:[{stone(0, 9)}]}}")
    eid, tag = made((4, 0, 4), READY)
    came = wait(lambda: shows(eid)["is"] != "idle", 60)
    forget()
    lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:cactus")
    step()
    out.append(("hurt as it stands at a chest", {"at it in": came, "shows": shows(eid), "heard": heard()}))
    step(40)                # (its sensor looks once in twenty ticks whether it was hurt, and the chest once in five who is there)
    out.append(("...whose lid comes down", {"heard": heard(), "in the chest": chest((8, 0, 4))}))

    # ---- green
    begin()
    for name, more in (("its time has come", 'next_weather_age:1L'), ("the last stage", 'weather_state:"weathered",next_weather_age:1L'),
                       ("waxed", "next_weather_age:-2L"), ("no time yet", "next_weather_age:-1L")):
        eid, tag = made((4, 0, 4), "NoAI:1b," + more)
        step()
        out.append((f"green: {name}", {**shows(eid), "due": due(tag)}))
        p.away()
    for state in GREEN:
        eid, tag = made((4, 0, 4), f'NoAI:1b,next_weather_age:-2L,weather_state:"{state}"')
        step()
        forget()
        lock.console(f"damage @e[tag={tag},limit=1] 1 minecraft:cactus")
        step()
        hurt = heard()
        step(22)            # (who has just been hurt dies unheard)
        forget()
        lock.console(f"kill @e[tag={tag}]")
        step()
        out.append((f"what one sounds like that is {state}", {"hurt": hurt, "dies": heard()}))
        p.away()

    # ---- a hand
    begin((2, 0, 4))
    eid, tag = made((4, 0, 4), 'NoAI:1b,weather_state:"exposed",equipment:{mainhand:{id:"minecraft:dirt",count:5},saddle:{id:"minecraft:poppy"}}')
    step(2)
    for name, item in (("an empty hand", None), ("an empty hand again", None), ("shears", "shears"), ("shears again", "shears"), ("honeycomb", "honeycomb"),
                       ("honeycomb again", "honeycomb"), ("an axe", "iron_axe"), ("an axe again", "iron_axe"), ("an axe on what is as new", "iron_axe")):
        forget()
        known = len(a.added)
        lock.console(f"gamemode survival {p.name_b}")
        lock.console(f"clear {p.name_b}")
        lock.sync()
        if item:
            lock.console(f"give {p.name_b} minecraft:{item} 1")
        b.select(0)
        lock.sync()
        b.c.send("interact", mc.interact(eid))
        lock.sync()
        step()
        out.append((f"a hand: {name}", {**shows(eid), "due": due(tag), "heard": heard(), "lies there": p.items_of(known), "events": [e[0] for e in a.level_events],
                                        "is worn by": p.query(p.name_b, "SelectedItem.components")}))

    # ---- a bolt
    begin()
    lock.console("gamerule minecraft:fire_spread_radius_around_player 0")
    eid, tag = made((8, 0, 8), 'NoAI:1b,Invulnerable:1b,weather_state:"weathered",next_weather_age:-2L')
    for name in ("one", "another", "a third"):
        x, y, z = w((8, 0, 8))
        lock.console(f"summon minecraft:lightning_bolt {x + 0.5!r} {y} {z + 0.5!r}")
        step(50)
        out.append((f"a bolt: {name}", {**shows(eid), "due": due(tag)}))
    lock.console("gamerule minecraft:fire_spread_radius_around_player 128")

    # ---- built: the golem and the chest it leaves, turned as the pumpkin was, by itself and beside another
    chests = {state: name for name, state in mc.BLOCK.items() if name.endswith("CopperChest")}

    def of_chest(place: tuple) -> tuple | None:
        """Which chest stands there, and which of its states."""
        state = a.block(*w(place))
        below = [s for s in chests if s - 1 <= state < s + 23]      # (its default is the second of its twenty-four)
        return (chests[below[0]], state - below[0]) if below else None

    for name, copper, facing, beside in (("copper, a pumpkin to the north", "copper_block", "north", None), ("exposed, to the west", "exposed_copper", "west", None),
                                         ("waxed and oxidized", "waxed_oxidized_copper", "south", None),
                                         ("weathered, beside a chest of new copper", "weathered_copper", "north", "copper_chest[facing=north]"),
                                         ("waxed, beside one that is not", "waxed_copper_block", "north", "exposed_copper_chest[facing=north]")):
        begin()
        if beside:
            block((5, 0, 4), beside)
        block((4, 0, 4), copper)
        step()
        forget()
        known = len(a.added)
        block((4, 1, 4), f"carved_pumpkin[facing={facing}]")
        step()
        found = p.new_of("kCopperGolem", known)
        out.append((f"built of {name}", {"golems": len(found), "is": [shows(e) for e in found], "chest": of_chest((4, 0, 4)), "beside": of_chest((5, 0, 4)),
                                         "heard": heard()}))
    begin()
    return {"copper_golem": out}
