# SPDX-License-Identifier: GPL-3.0-or-later
"""What a stack does because it says so itself (src/item/patched.hpp; docs/conventions/item-stacks.md, "What a stack says of
itself"): eaten, worn, mined with, whatever its item is. `compare.py records_probe -k components_eaten`, ...

Whoever uses one is B, in survival; A stands by and hears. What is drawn - how loud and how high a bite is, where a leap ends - is left out."""
import struct

import mcproto as mc

PARTS = {"components_eaten"}


class Bench:
    """B with something in the hand, and what came of what B did with it."""

    def __init__(self, p):
        self.p, self.seq = p, 0
        self.name_of = {i: "minecraft:" + n for n, i in mc.SOUND_IDS.items()}
        p.console("clear @a")
        p.console(f"effect clear {p.b.name}")
        p.console(f"gamemode survival {p.b.name}")
        p.b.send("set_carried_item", struct.pack(">h", 0))
        p.sync()

    def hold(self, what: str, where: str = "weapon.mainhand") -> None:
        """`/item replace`: "stone[food={...}] 2"."""
        self.p.console(f"item replace entity {self.p.b.name} {where} with {what}")
        self.p.sync()

    def use(self, hand: int = 0, yaw: float = 0.0, pitch: float = 0.0) -> None:
        self.seq += 1
        self.p.b.send("use_item", mc.varint(hand) + mc.varint(self.seq) + struct.pack(">ff", yaw, pitch))

    def use_on(self, pos: tuple, face: int = 1, hand: int = 0) -> None:
        self.seq += 1
        self.p.b.send("use_item_on", mc.varint(hand) + mc.pack_block_pos(*pos) + mc.varint(face) + struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(self.seq))

    def let_go(self) -> None:
        self.p.b.send("player_action", mc.varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(0))

    def heard(self, client, since: int) -> list:
        """What a client heard: the sound - by its name - and its source."""
        return [[self.name_of.get(s[0], s[0]) if isinstance(s[0], int) else s[0], s[1]] for s in client.heard[since:]]

    def facts(self, do, ticks: int) -> dict:
        """`do`, and what came of it in so many ticks."""
        p, b = self.p, self.p.b
        a_heard, b_heard, news, waits, packets = len(p.a.heard), len(b.heard), len(b.entity_log), len(b.cooldowns), len(b.log)
        do()
        p.run(ticks)
        return {"A hears": self.heard(p.a, a_heard), "B hears": self.heard(b, b_heard),
                "B is told of B": [what for name, eid, what in b.entity_log[news:] if name == "entity_event" and eid == b.entity_id],
                "waits": b.cooldowns[waits:], "food": [b.food, b.saturation], "health": b.health,
                "has": [[i, s] for i, s in enumerate(b.slots) if s], "effects": sorted(b.effects.get(b.entity_id, {})),
                "moved": sum(1 for name, _ in b.log[packets:] if name == "player_position")}


def eaten(p) -> list:
    out: list = []
    h = Bench(p)
    p.console(f"effect give {p.b.name} hunger 60 255")
    for _ in range(300):
        if p.b.food is not None and p.b.food <= 12:
            break
        p.run(1)
    p.console(f"effect clear {p.b.name}")
    p.run(2)
    gives = ("on_consume_effects:[{type:apply_effects,effects:[{id:speed,duration:2000},{id:poison,duration:2000}]},{type:remove_effects,effects:poison},"
             "{type:play_sound,sound:'entity.pig.ambient'}]")
    out.append(("how it begins", h.facts(lambda: None, 1)))
    for name, what, ticks in (
            ("a stone in no time, of two", "stone[consumable={consume_seconds:0,sound:{sound_id:'probe:gulp',range:8},%s},food={nutrition:1,saturation:0.5},use_remainder={id:bowl}] 2" % gives, 2),
            ("a stone, the last", "stone[consumable={consume_seconds:0},food={nutrition:1,saturation:0.5},use_remainder={id:bowl,count:3}]", 2),
            ("a tenth of a tick", "stone[consumable={consume_seconds:0.004}] 2", 2),
            ("a diamond in ten ticks", "diamond[consumable={consume_seconds:0.5,animation:drink},food={nutrition:1,saturation:0}]", 14),
            ("no food at all", "diamond[consumable={consume_seconds:0.2}] 2", 8),
            ("food that takes away", "diamond[consumable={consume_seconds:0.2},food={nutrition:0,saturation:-3}]", 8),
            ("a stew of a stick", "stick[consumable={consume_seconds:0.2},suspicious_stew_effects=[{id:night_vision,duration:2000}],potion_contents={potion:'swiftness'},"
                                  "ominous_bottle_amplifier=2]", 8),
            ("an apple with a potion in it", "apple[potion_contents={potion:'leaping'}]", 36),
            ("an apple that is none", "apple[!consumable] 2", 36),
            ("milk that leaves its bucket and more", "milk_bucket[use_remainder={id:bucket,count:2}]", 36),
            ("a leap", "stone[consumable={consume_seconds:0,on_consume_effects:[{type:teleport_randomly,diameter:0.001,directional_particles:false}]}] 2", 2),
            ("cleared", "stone[consumable={consume_seconds:0,on_consume_effects:[{type:clear_all_effects}]}] 2", 2),
            ("a snowball is thrown", "snowball[consumable={consume_seconds:0},use_remainder={id:bowl}]", 1),
            ("a pearl that is eaten is thrown", "ender_pearl[consumable={}] 2", 1)):
        h.hold(what)
        out.append((name, h.facts(h.use, ticks)))
    # Against a block: placed where it can be; eaten where the block that is clicked leaves no room.
    x, y, z = p.at(1, 0, 0)
    h.hold("stone[consumable={consume_seconds:0},food={nutrition:1,saturation:0,can_always_eat:true},use_remainder={id:bowl}] 3")
    out.append(("a stone against the ground", h.facts(lambda: h.use_on((x, y - 1, z)), 2)))
    h.hold("sweet_berries[consumable={consume_seconds:0}] 3")
    out.append(("berries on a stone, at once", h.facts(lambda: h.use_on((x, y, z)), 2)))
    # One who is full: only what can always be eaten.
    p.console(f"effect give {p.b.name} saturation 1 10")
    p.run(3)
    for always in ("false", "true"):
        h.hold(f"stone[consumable={{consume_seconds:0}},food={{nutrition:1,saturation:0,can_always_eat:{always}}}] 2")
        out.append((f"full, can_always_eat {always}", h.facts(h.use, 2)))
    # In the off hand, and by somebody who has everything.
    h.hold("air")
    h.hold("stone[consumable={consume_seconds:0},use_remainder={id:bowl}]", "weapon.offhand")
    out.append(("out of the off hand", h.facts(lambda: h.use(1), 2)))
    p.console(f"gamemode creative {p.b.name}")
    h.hold("stone[consumable={consume_seconds:0},use_remainder={id:bowl}] 2")
    out.append(("in creative mode", h.facts(h.use, 2)))
    p.console(f"setblock {x} {y} {z} air")
    p.console("kill @e[type=!player]")
    p.console(f"effect clear {p.b.name}")
    p.console("clear @a")
    p.run(2)
    return out


def record(p) -> dict:
    parts = {"components_eaten": eaten}
    return {part: play(p) for part, play in parts.items() if not p.only or part in p.only}
