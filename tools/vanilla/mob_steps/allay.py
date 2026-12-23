# SPDX-License-Identifier: GPL-3.0-or-later
"""An allay, step by step: what a hand does to it, a shard as it dances, a note block it hears, what it finds and brings - and
what an operator is told of its tag and its Brain on the way (Allay, AllayAi). Where a step waits, the tick it came in is no part
of it unless nothing of it is drawn: an allay strolls."""
import re

import mcproto as mc

PARTS = {"allay"}

STILL = ',attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:flying_speed",base:0d}]'
ALLAY = mc._constants("entities.hpp", "allay")
MEMORIES = ("liked_player", "liked_noteblock_position", "liked_noteblock_cooldown_ticks", "item_pickup_cooldown_ticks")
BRAINS = mc.DEBUG_SUBSCRIPTION["kBrains"]


def record(p) -> dict:
    a, b, lock, w, at = p.a, p.b, p.lock, p.w, p.at
    out = []
    names = {v: k for k, v in mc.SOUND_IDS.items() if k.startswith(("entity.allay.item", "block.amethyst_block.chime"))}
    likes_b = "Brain:{memories:{\"minecraft:liked_player\":{value:[I;%d,%d,%d,%d]}}}" % tuple(
        int.from_bytes(bytes.fromhex(mc.offline_uuid(p.name_b))[i:i + 4], "big", signed=True) for i in range(0, 16, 4))

    def step(ticks: int = 1) -> None:
        for _ in range(ticks):
            lock.run(1)
            a.absorb()
            b.absorb()

    def begin(stands: tuple | None = None) -> None:
        """A plot with nothing on it, by night, and B whole and with nothing in its hands: at `stands`, or beside the plot."""
        p.away()
        p.clear_plot()
        lock.console("time set 18000")
        lock.console(f"gamemode survival {p.name_b}")
        lock.console(f"clear {p.name_b}")
        if stands is None:
            lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
        else:
            x, y, z = w(stands)
            lock.console(f"tp {p.name_b} {x + 0.5!r} {y} {z + 0.5!r} -90 0")
        lock.sync()
        step(2)
        for told_of in (a.sounds, a.voices, a.events, a.takes):
            del told_of[:]

    def made(place: tuple, more: str = "") -> tuple:
        """An allay in the middle of a cell: its id, and a tag of its own."""
        p.summoned[0] += 1
        tag = f"mw{p.summoned[0]}"
        x, y, z = w(place)
        known = len(a.added)
        lock.console(f'summon minecraft:allay {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp","{tag}"],PersistenceRequired:1b{more}}}')
        lock.sync()
        a.absorb()
        (eid,) = p.new_of("kAllay", known)
        return eid, tag

    def lies(place: tuple, item: str, count: int, more: str = "") -> None:
        x, y, z = w(place)
        lock.console(f'summon minecraft:item {x + 0.5!r} {y} {z + 0.5!r} {{Tags:["mp"],Item:{{id:"minecraft:{item}",count:{count}{more}}}}}')

    def click(eid: int, item: str | None, count: int = 1, hand: int = 0) -> None:
        """B's right button on it, with so many of an item in its hand - which keeps what is left of them."""
        lock.console(f"clear {p.name_b}")
        lock.sync()
        if item:
            lock.console(f"give {p.name_b} minecraft:{item} {count}")
        b.select(0)
        lock.sync()
        b.c.send("interact", mc.interact(eid, hand))
        lock.sync()
        step()

    def memories(eid: int) -> dict:
        told = {}
        for line in (a.values.get((eid, BRAINS)) or {}).get("memories", []):
            key, _, text = line.partition(": ")
            if key in MEMORIES:
                told[key] = re.sub(r" \(ttl: \d+\)", " (ttl)", text).replace(p.name_b, "B")
        return told

    def facts(eid: int, tag: str) -> dict:
        data = a.data.get(eid, {})
        return {"holds": (a.worn.get(eid) or {}).get(0), "dances": data.get(ALLAY["kDancing"], False), "may be two": data.get(ALLAY["kCanDuplicate"], True),
                "carries": p.of_tag(tag, "Inventory"), "carried, as a brain tells": (a.values.get((eid, BRAINS)) or {}).get("inventory"),
                "cooldown": p.of_tag(tag, "DuplicationCooldown"), "picks up": p.of_tag(tag, "CanPickUpLoot"),
                "likes": memories(eid).get("liked_player")}

    def heard() -> list:
        """What was heard with the mob that A was told of: not what it says by itself, which is drawn."""
        got = [(names[sound], volume, pitch) for sound, _, volume, pitch in a.voices if sound in names]
        del a.voices[:]
        return got

    def wait(what, ticks: int) -> int | None:
        for tick in range(1, ticks + 1):
            step()
            if what():
                return tick
        return None

    # ---- a hand
    begin((2, 0, 4))
    eid, tag = made((4, 1, 4), STILL)
    step(2)
    out.append(("as it is made", facts(eid, tag)))
    for name, item, count, hand in (("given a diamond", "diamond", 3, 0), ("given another", "diamond", 2, 0), ("the other hand, empty", None, 0, 1),
                                    ("an empty hand", None, 0, 0), ("an empty hand again", None, 0, 0), ("a shard, and it does not dance", "amethyst_shard", 2, 0)):
        known = len(a.added)
        click(eid, item, count, hand)
        out.append((f"a hand: {name}", {**facts(eid, tag), "heard": heard(), "lies there": p.items_of(known),
                                        "B has": sorted((s for s in b.slots.values() if s), key=str)}))
    begin((2, 0, 4))
    eid, tag = made((4, 1, 4), STILL + ',equipment:{mainhand:{id:"minecraft:emerald",count:1}},Inventory:[{id:"minecraft:emerald",count:5}]')
    step()
    known = len(a.added)
    click(eid, None)
    out.append(("what it carried falls", {**facts(eid, tag), "lies there": p.items_of(known)}))

    # ---- a tag: what is read of it, and what is not
    begin()
    for name, more in (("a list of two", 'Inventory:[{id:"minecraft:dirt",count:40},{id:"minecraft:dirt",count:40}]'),
                       ("a list of two kinds", 'Inventory:[{id:"minecraft:dirt",count:4},{id:"minecraft:sand",count:4}]'),
                       ("no list", 'Inventory:{id:"minecraft:dirt"}'), ("a cooldown", "DuplicationCooldown:77L"),
                       ("a cooldown below nought", "DuplicationCooldown:-3L"), ("one longer than an int", "DuplicationCooldown:5000000000L"),
                       ("it may pick up", "CanPickUpLoot:1b"), ("a listener", 'listener:{event_delay:9,selector:{tick:-1L}}'),
                       ("half a listener", 'listener:{event_delay:9}')):
        eid, tag = made((4, 1, 4), STILL + "," + more)
        out.append((f"a tag: {name}", {**facts(eid, tag), "listener": p.of_tag(tag, "listener")}))
        p.away()

    # ---- a jukebox: it dances, is doubled, and stops
    begin((2, 0, 4))
    eid, tag = made((4, 1, 4), STILL)
    far, far_tag = made((14, 1, 15), STILL)
    lock.console(f'setblock {at((6, 0, 4))} jukebox[has_record=true]{{RecordItem:{{id:"minecraft:music_disc_13",count:1}},ticks_since_song_started:1L}}')
    lock.sync()
    tick = wait(lambda: a.data.get(eid, {}).get(ALLAY["kDancing"]), 25)
    out.append(("a jukebox", {"in": tick, "near": facts(eid, tag), "far": facts(far, far_tag)}))
    known = len(a.added)
    del a.events[:]
    click(eid, "amethyst_shard", 2)
    twins = p.new_of("kAllay", known)
    out.append(("a shard", {**facts(eid, tag), "heard": heard(), "more of them": len(twins), "hearts": [e == eid for e, event in a.events if event == 18],
                            "B has": sorted((s for s in b.slots.values() if s), key=str)}))
    lock.console(f"setblock {at((6, 0, 4))} air")
    lock.sync()
    out.append(("the jukebox gone", {"in": wait(lambda: not a.data.get(eid, {}).get(ALLAY["kDancing"]), 25)}))

    # ---- a note block
    begin()
    eid, tag = made((4, 1, 4), STILL + ',equipment:{mainhand:{id:"minecraft:diamond",count:1}},' + likes_b)
    lock.console(f"setblock {at((10, 0, 6))} note_block")
    lock.console(f"setblock {at((4, 0, 9))} note_block")
    step(2)
    for name, beside in (("a note block", (11, 0, 6)), ("another, which it does not hear", (5, 0, 9))):
        lock.console(f"setblock {at(beside)} redstone_block")
        lock.sync()
        before = memories(eid).get("liked_noteblock_position")
        tick = wait(lambda: memories(eid).get("liked_noteblock_position") != before, 12)
        told = memories(eid)
        out.append((name, {"in": tick, "what it was": told.get("liked_noteblock_position") == before, "for": told.get("liked_noteblock_cooldown_ticks")}))
    lock.console(f"setblock {at((10, 0, 6))} stone")
    lock.sync()
    step(3)
    out.append(("no note block any more", {"position": memories(eid).get("liked_noteblock_position"), "likes": memories(eid).get("liked_player")}))

    # ---- it finds, and brings: what of it is not drawn
    begin((2, 0, 4))
    lies((12, 0, 6), "diamond", 3, ',components:{"minecraft:custom_name":"x"}')
    lies((11, 0, 6), "emerald", 3)
    lock.sync()
    step()
    eid, tag = made((9, 1, 4), ',equipment:{mainhand:{id:"minecraft:diamond",count:1}},' + likes_b)
    found = wait(lambda: any(by == eid for _, by, _ in a.takes), 300)
    out.append(("it finds", {"found": found is not None, "took": [count for _, by, count in a.takes if by == eid], **facts(eid, tag)}))
    known = len(a.added)
    brought = wait(lambda: bool(p.items_of(known)), 400)
    out.append(("it brings", {"brought": brought is not None, "waits": memories(eid).get("item_pickup_cooldown_ticks"), "picks up": p.of_tag(tag, "CanPickUpLoot")}))

    # ---- it dies
    begin()
    eid, tag = made((4, 1, 4), STILL + ',equipment:{mainhand:{id:"minecraft:diamond",count:1}},Inventory:[{id:"minecraft:diamond",count:5}]')
    step()
    known = len(a.added)
    lock.console(f"kill @e[tag={tag}]")
    lock.sync()
    a.absorb()
    out.append(("it dies", {"lies there": p.items_of(known)}))
    p.away()
    return {"allay": out}
