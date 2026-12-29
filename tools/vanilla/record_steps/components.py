# SPDX-License-Identifier: GPL-3.0-or-later
"""What a stack does because it says so itself (src/item/patched.hpp; docs/conventions/item-stacks.md, "What a stack says of
itself"): eaten, worn, mined with, whatever its item is. `compare.py records_probe -k components_eaten`, ...

Whoever uses one is B, in survival; A stands by and hears. What is drawn - how loud and how high a bite is, where a leap ends - is left out."""
import math
import struct

import mcproto as mc

PARTS = {"components_eaten", "components_worn", "components_mined", "components_burnt", "components_waited", "components_weapon", "components_damage_type", "components_reach", "components_stab", "components_charge", "components_block", "components_saved", "components_mended", "components_hidden", "components_swung", "components_composted", "components_burning", "components_brewed", "components_allowed", "components_transformed", "components_mobs"}


def once(swings: list) -> list:
    """Vanilla sends the same swing twice where an arm begins it twice in a tick - a block that is placed, a hit behind a use; here it is told once: Game::swing."""
    return [how for i, how in enumerate(swings) if i == 0 or how != swings[i - 1]]


class Bench:
    """B with something in the hand, and what came of what B did with it."""
    home = None         # where B stands as the module begins: the parts before may have taken it elsewhere

    def __init__(self, p):
        self.p, self.seq = p, 0
        self.name_of = {i: "minecraft:" + n for n, i in mc.SOUND_IDS.items()}
        p.console("clear @a")
        p.console(f"effect clear {p.b.name}")
        p.console(f"gamemode survival {p.b.name}")
        p.console(f"tp {p.b.name} {self.home[0]} {self.home[1]} {self.home[2]}")
        # (Who stands in water that a part before has left is heard to swim, now and then.)
        x, y, z = (math.floor(v) for v in self.home)
        for _ in range(2):
            p.console(f"fill {x - 9} {y} {z - 9} {x + 9} {y + 2} {z + 9} air replace water")
        # (A player heals, and in a peaceful world is fed, by ticks of its own, one a loop of the server: so not at all, and full to begin with.)
        p.console("gamerule natural_health_regeneration false")
        p.console(f"effect give {p.b.name} saturation 1 20 true")
        p.console(f"effect give {p.b.name} instant_health 1 4 true")    # (what the parts before took: all of them together are a life)
        p.run(3)
        p.console(f"effect clear {p.b.name}")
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
        """What a client heard: the sound - by its name - and its source. (No footsteps: when one falls goes by how far somebody has walked ever since he came.)"""
        heard = [[self.name_of.get(s[0], s[0]) if isinstance(s[0], int) else s[0], s[1]] for s in client.heard[since:]]
        return [s for s in heard if not str(s[0]).endswith(".step")]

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


class Fight(Bench):
    """B looks south at a pig of two hundred points that stands still a block and a half from it."""

    def __init__(self, p):
        super().__init__(p)
        p.console("gamerule mob_drops false")       # (what a pig leaves is drawn, and B stands where it falls)
        self.x, self.y, self.z = p.b.pos
        self.stand()

    def stand(self, off: float = 1.5, more: str = "") -> None:
        self.p.console("kill @e[tag=prey]")
        self.p.console(f'summon pig {self.x} {self.y} {self.z + off} {{Tags:[prey],NoAI:1b,Silent:1b,Health:200f,attributes:[{{id:"max_health",base:200d}}]{more}}}')
        self.look(0.0, 10.0)
        self.p.run(30)                      # (and the arm has rested)

    def look(self, yaw: float, pitch: float) -> None:
        self.p.b.send("move_player_rot", struct.pack(">ffB", yaw, pitch, 1))

    def prey(self) -> int:
        """The pig's number: of all there are, the one that B was told of last."""
        return max(eid for eid, e in self.p.b.entities.items() if e.type == mc.ENTITY_TYPE["kPig"])

    def attack(self, eid: int | None = None) -> None:
        self.p.b.send_together(("attack", mc.varint(self.prey() if eid is None else eid)), ("punch",))

    def stab(self) -> None:
        self.p.b.send("player_action", mc.varint(8) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(0))

    def fought(self, do, ticks: int = 3) -> dict:
        """facts(), with what became of the pig: the points it has, what hurt it, how the arm was seen to swing."""
        p = self.p
        hits, arms = len(p.a.damage_events), len(p.a.entity_log)
        out = self.facts(do, ticks)
        out["its health"] = p.said(p.a, "data get entity @e[tag=prey,limit=1] Health")
        out["hurt by"] = [e[1] for e in p.a.damage_events[hits:]]
        out["A sees"] = once([e[2] for e in p.a.entity_log[arms:] if e[0] == "swing_animation" and e[1] == p.b.entity_id])
        return out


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
        p.console("kill @e[type=!player]")          # (a pearl comes down where and when it does)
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


def worn(p) -> list:
    out: list = []
    h = Bench(p)
    p.console("difficulty normal")
    b = p.b

    def on(client, eid: int) -> list:
        """What a client sees somebody wear."""
        e = client.entities.get(eid)
        return sorted([slot, stack] for slot, stack in e.equipment.items()) if e else []

    def wears(do, ticks: int = 2) -> dict:
        return {**h.facts(do, ticks), "seen on B": on(p.a, b.entity_id)}
    for name, what in (
            ("a stone on the head", "stone[equippable={slot:head,equip_sound:{sound_id:'probe:clink',range:8},asset_id:'probe:look',camera_overlay:'probe:eyes'}]"),
            ("two more of them", "stone[equippable={slot:head,equip_sound:{sound_id:'probe:clink',range:8},asset_id:'probe:look',camera_overlay:'probe:eyes'}] 2"),
            ("dirt on it, for the stone", "dirt[equippable={slot:head}]"),
            ("two of dirt with a name", "dirt[equippable={slot:head},custom_name='x'] 2"),
            ("in the off hand", "stick[equippable={slot:offhand}] 5"), ("in the main hand", "stick[equippable={slot:mainhand}]"),
            ("on the body", "stick[equippable={slot:body}]"), ("where a saddle is", "stick[equippable={slot:saddle}]"),
            ("a helmet on the legs", "iron_helmet[equippable={slot:legs}]"), ("a helmet that is none", "iron_helmet[!equippable]"),
            ("not swapped", "stick[equippable={slot:feet,swappable:false}]"), ("for a pig", "stick[equippable={slot:feet,allowed_entities:pig}]"),
            ("for a player", "stick[equippable={slot:feet,allowed_entities:[pig,player]},use_remainder={id:bowl}]"),
            ("eaten, not worn", "stick[equippable={slot:feet},consumable={consume_seconds:0}] 2"), ("a saddle", "saddle"),
            ("a bow is drawn", "bow[equippable={slot:feet}]")):
        h.hold(what)
        out.append((name, wears(h.use)))
        h.let_go()
        p.run(1)
    p.console(f"clear {b.name}")
    # What hits its wearer wears it; the shift-click that puts it on; and what a mob is given.
    for says in ("true", "false"):
        h.hold(f"stick[equippable={{slot:chest,damage_on_hurt:{says}}},max_stack_size=1,max_damage=50,damage=0]", "armor.chest")
        p.console(f"effect give {b.name} instant_health 1 4")
        p.run(12)
        out.append((f"hit, damage_on_hurt {says}", wears(lambda: p.console(f"damage {b.name} 9 minecraft:mob_attack"))))
    h.hold("air", "armor.chest")
    for name, what in (("shift-clicked", "stone[equippable={slot:chest}] 3"), ("shift-clicked, for a pig", "stone[equippable={slot:chest,allowed_entities:pig}]")):
        h.hold(what)
        out.append((name, wears(lambda: b.send("container_click", mc.varint(0) + mc.varint(b.state_id) + struct.pack(">hb", 36, 0) + mc.varint(1) + mc.varint(0) + b"\x00"))))
    p.console(f"clear {b.name}")
    p.console(f"summon cow {p.w(1, 0, 2)} {{NoAI:1b,Silent:1b,Tags:[c]}}")
    p.run(2)
    cow = next(i for i, e in p.b.entities.items() if e.type == mc.ENTITY_TYPE["kCow"])
    for name, what in (("for a cow", "stick[equippable={slot:head,equip_on_interact:true,can_be_sheared:true,shearing_sound:'entity.pig.ambient',allowed_entities:cow}] 3"),
                       ("one more", "stick[equippable={slot:head,equip_on_interact:true}]"), ("on its feet", "stick[equippable={slot:feet,equip_on_interact:true}]"),
                       ("not by a click", "stick[equippable={slot:legs}]"), ("for a pig", "stick[equippable={slot:legs,equip_on_interact:true,allowed_entities:pig}]"),
                       ("shears", "shears"), ("shears again", "shears")):
        h.hold(what)
        out.append((f"on a cow: {name}", {**wears(lambda: b.send("interact", mc.interact(cow, 0))), "seen on the cow": on(p.b, cow)}))
    p.console("kill @e[type=!player]")
    p.console("kill @e[type=item]")                 # (what the cow leaves is drawn)
    # Out of a dispenser, on who stands before it.
    p.console(f"clear {b.name}")
    x, y, z = p.at(4, 0, 0)
    p.console(f"tp {b.name} {x - 0.5} {y} {z + 0.5}")
    p.run(2)
    for name, item, says in (("dispensable", "stone", '{slot:"head"}'), ("not dispensable", "stone", '{slot:"feet",dispensable:false}'), ("for a pig", "stone", '{slot:"feet",allowed_entities:"pig"}'),
                             ("on the body", "stone", '{slot:"body"}'), ("a boot on the legs", "iron_boots", '{slot:"legs"}')):
        p.console(f'setblock {x} {y} {z} dispenser[facing=west]{{Items:[{{Slot:0b,id:"minecraft:{item}",count:1,components:{{equippable:{says}}}}}]}}')
        out.append((f"out of a dispenser: {name}", {**wears(lambda: p.console(f"setblock {x} {y + 1} {z} redstone_block"), 8),
                                                    "fell": p.said(p.a, "execute if entity @e[type=item,distance=..20]")}))
        p.console(f"fill {x} {y} {z} {x} {y + 1} {z} air")
        p.console("kill @e[type=item]")
        p.run(2)
    p.console("clear @a")
    p.run(2)
    return out


def mined(p) -> list:
    out: list = []
    h = Bench(p)
    x, y, z = p.at(1, 0, 1)

    def dig(action: int) -> None:
        h.seq += 1
        p.b.send("player_action", mc.varint(action) + mc.pack_block_pos(x, y, z) + bytes([1]) + mc.varint(h.seq))

    def broke(ticks: int) -> dict:
        """He begins, says after so many ticks that it is done, and what came of it by then and later."""
        dig(0)
        p.run(ticks)
        dig(2)
        p.run(2)
        there = p.said(p.a, f"execute if block {x} {y} {z} air")
        fell = p.said(p.a, "execute if entity @e[type=item,distance=..20]")
        return {"gone": there, "fell": fell, "has": [[i, s] for i, s in enumerate(p.b.slots) if s]}
    rows = (
        ("at once, and it drops", "stone", "rules:[{blocks:stone,speed:1000,correct_for_drops:true}],damage_per_block:2", 0),
        ("at once, and it drops nothing", "stone", "rules:[{blocks:stone,speed:1000,correct_for_drops:false}]", 0),
        ("by a tag", "iron_block", "rules:[{blocks:'#mineable/pickaxe',speed:150,correct_for_drops:true}]", 1),
        ("the first rule that names it", "stone", "rules:[{blocks:stone,correct_for_drops:true},{blocks:[dirt,stone],speed:1000,correct_for_drops:false}]", 0),
        ("the speed of the rest", "stone", "rules:[],default_mining_speed:1000", 0),
        ("not so fast", "stone", "rules:[],default_mining_speed:10", 5),
        ("ten a tick, and long enough", "dirt", "rules:[],default_mining_speed:4", 4),
        ("backwards", "dirt", "rules:[],default_mining_speed:-4", 4),
        ("what breaks at once wears nothing", "torch", "rules:[],damage_per_block:3", 0),
        ("and what does not is worn by a block", "dirt", "rules:[],default_mining_speed:1000,damage_per_block:9", 0),
        ("...to its end", "dirt", "rules:[],default_mining_speed:1000,damage_per_block:10", 0))
    for name, block, tool, ticks in rows:
        p.console(f"setblock {x} {y} {z} {block}")
        h.hold(f"stick[tool={{{tool}}},max_stack_size=1,max_damage=10,damage=0]")
        p.run(1)
        out.append((name, broke(ticks)))
        p.console("kill @e[type=item]")
        p.run(1)
    p.console(f"setblock {x} {y} {z} stone")
    h.hold("diamond_pickaxe[!tool]")
    out.append(("a pickaxe that is none", broke(8)))
    p.console(f"gamemode creative {p.b.name}")
    for creative in ("false", "true"):
        p.console(f"setblock {x} {y} {z} stone")
        h.hold(f"stick[tool={{rules:[],can_destroy_blocks_in_creative:{creative}}}]")
        out.append((f"in creative mode, {creative}", broke(0)))
    p.console(f"setblock {x} {y} {z} air")
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def burnt(p) -> list:
    out: list = []
    x, y, z = p.at(3, 0, 3)
    p.console("clear @a")

    def lies(ticks: int) -> list:
        """What lies there after so many ticks: each by its tag."""
        p.run(ticks)
        return [i for i in range(8) if any("Test passed" in str(m) or "conditional.pass" in str(m) for m in p.said(p.a, f"execute if entity @e[type=item,tag=i{i}]"))]

    def drop(*stacks: tuple) -> None:
        for i, (item, says) in enumerate(stacks):
            p.console(f'summon item {x + 0.5} {y} {z + 0.5} {{Tags:["i{i}"],PickupDelay:32767,Item:{{id:"minecraft:{item}",count:1,components:{{{says}}}}}}}')
    fires = (("stone", ""), ("diamond", 'damage_resistant:{types:"#is_fire"}'), ("netherite_ingot", '"!damage_resistant":{}'), ("netherite_scrap", ""),
             ("stick", 'damage_resistant:{types:"in_fire"}'), ("coal", 'damage_resistant:{types:["lava","on_fire"]}'), ("dirt", 'damage_resistant:{types:"#is_explosion"}'),
             ("nether_star", ""))
    # What resists lava alone: in the lava, and when that is gone.
    drop(("dirt", 'damage_resistant:{types:"lava"}'), ("coal", 'damage_resistant:{types:["lava","on_fire"]}'), ("stone", ""))
    p.run(1)
    p.console(f"setblock {x} {y} {z} lava")
    there = lies(120)
    p.console(f"fill {x - 8} {y} {z - 8} {x + 8} {y + 3} {z + 8} air replace lava")
    out.append(("what resists lava alone", {"in it": there, "out of it, twenty": lies(20), "a hundred and forty": lies(120)}))
    p.console(f"fill {x - 8} {y} {z - 8} {x + 8} {y + 3} {z + 8} air replace fire")
    p.console("kill @e[type=item]")
    p.run(2)
    for name, block in (("fire", "fire"), ("lava", "lava"), ("a campfire", "campfire"), ("a cactus", "cactus")):
        drop(*fires)
        p.run(1)
        if name == "fire":
            p.console(f"setblock {x} {y - 1} {z} netherrack")
        p.console(f"setblock {x} {y} {z} {block}")
        out.append((f"in {name}", {"after ten": lies(10), "after thirty": lies(20), "after eighty": lies(50)}))
        p.console(f"setblock {x} {y} {z} air")
        for left in ("lava", "fire"):               # (what has run and spread from it goes on for a while)
            p.console(f"fill {x - 8} {y} {z - 8} {x + 8} {y + 3} {z + 8} air replace {left}")
        p.console("kill @e[type=item]")
        p.run(2)
    drop(*fires)
    p.run(1)
    p.console(f"summon tnt {x + 1.5} {y} {z + 0.5} {{fuse:1}}")
    out.append(("blown up", {"left": lies(4)}))
    # (How deep it dug is drawn, and what is set there later would fall.)
    for low, high, of in ((-3, -2, "dirt"), (-1, -1, "grass_block")):
        p.console(f"fill {x - 6} {y + low} {z - 6} {x + 8} {y + high} {z + 6} {of} replace air")
    p.console("kill @e[type=item]")
    drop(("stone", ""))
    p.run(1)
    p.console("item replace entity @e[type=item,tag=i0] contents with stick[damage_resistant={types:'#is_fire'}]")
    p.console(f"setblock {x} {y} {z} lava")
    out.append(("another in its place, in lava", {"after thirty": lies(30)}))
    p.console(f"setblock {x} {y} {z} air")
    p.console("kill @e[type=item]")
    h = Bench(p)
    for says in ("cactus", "fall", "'#is_fire'"):
        h.hold(f"stick[equippable={{slot:chest}},damage_resistant={{types:{says}}},max_stack_size=1,max_damage=50,damage=0]", "armor.chest")
        for kind in ("cactus", "in_fire"):
            p.run(12)
            out.append((f"worn, resists {says}, hurt by {kind}", h.facts(lambda k=kind: p.console(f"damage {p.b.name} 2 minecraft:{k}"), 2)))
    p.console("clear @a")
    p.run(2)
    return out


def waited(p) -> list:
    out: list = []
    h = Bench(p)
    at_once = "consumable={consume_seconds:0}"
    for name, what, ticks in (
            ("a stone", f"stone[{at_once},use_cooldown={{seconds:60}}] 9", 1), ("...again", "", 1),
            ("of a group", f"stick[{at_once},use_cooldown={{seconds:5,cooldown_group:'probe:group'}}] 9", 1), ("another of the group", f"dirt[{at_once},use_cooldown={{seconds:1,cooldown_group:'probe:group'}}] 9", 1),
            ("one that says no group", f"dirt[{at_once}] 9", 1), ("for a pearl", f"dirt[{at_once},use_cooldown={{seconds:5,cooldown_group:ender_pearl}}] 9", 1), ("the pearl", "ender_pearl 4", 1),
            ("less than a tick", f"coal[{at_once},use_cooldown={{seconds:0.01}}] 9", 3), ("for ever", f"clay[{at_once},use_cooldown={{seconds:3e38}}] 9", 3), ("...again", "", 3),
            ("three years", f"flint[{at_once},use_cooldown={{seconds:107000000}}] 9", 3), ("...again", "", 3),
            ("eaten in a while", "apple[consumable={consume_seconds:0.2},food={nutrition:1,saturation:1,can_always_eat:true},use_cooldown={seconds:0.5}] 9", 20),
            ("a snowball", "snowball[use_cooldown={seconds:2}] 9", 1), ("a second", "", 45), ("a third", "", 1), ("a pearl with none", "ender_pearl[!use_cooldown] 9", 1),
            ("a hat", "diamond[equippable={slot:head},use_cooldown={seconds:0.5}]", 12), ("a horn", "goat_horn[instrument=ponder_goat_horn,use_cooldown={seconds:0.5,cooldown_group:'probe:horn'}]", 3),
            ("a book", "written_book[written_book_content={title:x,author:y,pages:[]},use_cooldown={seconds:0.5}]", 12),
            ("a bucket", "milk_bucket[use_cooldown={seconds:0.5}]", 45), ("a bow with nothing to shoot", "bow[use_cooldown={seconds:0.5}]", 12)):
        if what:
            h.hold(what)
        named = name
        while named in {n for n, _ in out}:
            named += " (again)"
        facts = h.facts(h.use, ticks)
        facts.pop("moved")                  # (a pearl comes down when it does)
        facts.pop("health")
        # (When it is over goes by ticks of the player's own: that it is is asked below.)
        facts["waits"] = [w for w in facts["waits"] if w[1] != 0]
        out.append((named, facts))
        h.let_go()
        p.run(1)
    # Over, and told of: one of ten ticks, one of less than one, one that is over as Java adds.
    for name, seconds in (("ten ticks", "0.5"), ("less than one", "0.01"), ("more than there are", "3e38")):
        h.hold(f"flint[{at_once},use_cooldown={{seconds:{seconds},cooldown_group:'probe:over'}}] 9")
        since = len(p.b.cooldowns)
        h.use()
        p.run(1)
        for _ in range(60):
            if ("probe:over", 0) in p.b.cooldowns[since:]:
                break
            p.run(1)
        told = [list(w) for w in p.b.cooldowns[since:] if w[0] == "probe:over"]
        out.append((f"over: {name}", {"told": told, "again": h.facts(h.use, 1)["has"]}))
        for _ in range(60):
            p.sync()
    # Used on a block: placed; and what a shield's holder waits for that an axe put down is a cooldown of the shield's group.
    x, y, z = p.at(1, 0, 0)
    h.hold("stone[use_cooldown={seconds:0.5}] 9")
    for name in ("placed", "placed again, at once"):
        out.append((name, h.facts(lambda: h.use_on((x, y - 1, z)), 1)))
        p.console(f"setblock {x} {y} {z} air")
    p.run(12)
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def armed(p) -> list:
    out: list = []
    h = Fight(p)
    for name, what, times in (
            ("a stick that wears by four", "stick[weapon={item_damage_per_attack:4},max_stack_size=1,max_damage=10,damage=0]", 3),
            ("a stick that is no weapon", "stick[max_stack_size=1,max_damage=10,damage=0]", 1),
            ("a weapon that does not wear", "stick[weapon={item_damage_per_attack:0},max_stack_size=1,max_damage=10,damage=0]", 1),
            ("an axe that is no weapon", "iron_axe[!weapon]", 1), ("an axe that wears by nine", "iron_axe[weapon={item_damage_per_attack:9}]", 1),
            ("a stick with all there is", "stick[weapon={item_damage_per_attack:2147483647},max_stack_size=1,max_damage=10,damage=5]", 1)):
        h.hold(what)
        for i in range(times):
            p.run(30)
            out.append((f"{name}, {i + 1}", h.fought(h.attack)))
    # A holds a shield up, and B puts it down.
    p.console(f"gamemode survival {p.a.name}")
    for seconds in ("0", "0.02", "0.03", "2", "3e38"):
        p.console(f"item replace entity {p.a.name} weapon.mainhand with shield")
        h.hold(f"stick[weapon={{disable_blocking_for_seconds:{seconds}}}]")
        p.a.send("use_item", mc.varint(0) + mc.varint(1) + struct.pack(">ff", 0.0, 0.0))
        p.run(30)
        waits = len(p.a.cooldowns)
        p.console(f"execute as {p.a.name} at @s rotated ~ 0 run tp {p.b.name} ^ ^ ^2")
        p.run(2)
        h.attack(p.a.entity_id)
        p.run(3)
        told = p.a.cooldowns[waits:]
        out.append((f"a shield, for {seconds} seconds", {"A waits": told, "A has": p.a.health}))
        p.a.send("player_action", mc.varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(0))
        p.console(f"item replace entity {p.a.name} weapon.mainhand with air")
        p.run(45)
    p.console(f"gamemode creative {p.a.name}")
    p.console("kill @e[tag=prey]")
    p.console("clear @a")
    p.run(2)
    return out


def typed(p) -> list:
    out: list = []
    h = Fight(p)
    for name, what in (("a cactus", "stick[damage_type=cactus]"), ("fire", "stick[damage_type=in_fire]"), ("what goes by armor and all", "stick[damage_type=generic_kill]"),
                       ("a fall", "iron_sword[damage_type=fall]"), ("a mace's own", "mace[damage_type=magic]"), ("nothing said", "stick")):
        h.hold(what)
        p.run(30)
        out.append((f"hit with {name}", h.fought(h.attack)))
    p.console("effect give @e[tag=prey] fire_resistance 1000")
    h.hold("stick[damage_type=in_fire]")
    p.run(30)
    out.append(("fire, and it does not burn", h.fought(h.attack)))
    h.stand(3.0)
    for what in ("iron_spear", "iron_spear[!damage_type]", "iron_spear[damage_type=sting]"):
        h.hold(what)
        p.run(30)
        out.append((f"stabbed with {what}", h.fought(h.stab)))
        p.console(f"tp @e[tag=prey] {h.x} {h.y} {h.z + 3.0}")
    p.console("kill @e[tag=prey]")
    p.console("clear @a")
    p.run(2)
    return out


def reached(p) -> list:
    out: list = []
    h = Fight(p)
    rows = (("far", "stick[attack_range={max_reach:20}]", (1.5, 10.0, 22.5, 24.5)), ("not near", "stick[attack_range={min_reach:5,max_reach:8}]", (1.5, 2.6, 6.0, 11.0, 12.5)),
            ("nothing said", "stick", (5.5, 7.5)), ("the least over the most", "stick[attack_range={min_reach:9,max_reach:4}]", (1.5, 6.5)),
            ("no reach at all", "stick[attack_range={max_reach:0,hitbox_margin:0}]", (1.5, 3.8)), ("a spear that has none", "iron_spear[!attack_range]", (1.5, 4.0)))
    for mode in ("survival", "creative"):
        p.console(f"gamemode {mode} {p.b.name}")
        for name, what, places in rows:
            h.hold(what)
            for off in places:
                h.stand(off)
                out.append((f"{mode}, {name}, {off} blocks", {k: v for k, v in h.fought(h.attack).items() if k in ("hurt by", "its health")}))
    p.console(f"gamemode survival {p.b.name}")
    for what, places in (("iron_spear[attack_range={max_reach:10}]", (1.5, 8.0, 10.2, 11.5)), ("iron_spear[attack_range={min_reach:3,max_reach:6,hitbox_margin:1}]", (2.4, 5.0, 6.5)),
                         ("iron_spear[!attack_range]", (1.5, 3.2, 4.0))):
        h.hold(what)
        for off in places:
            h.stand(off)
            h.look(0.0, 10.0)
            p.run(2)
            out.append((f"stabbed with {what}, {off} blocks", {k: v for k, v in h.fought(h.stab).items() if k in ("hurt by", "its health")}))
    p.console("kill @e[tag=prey]")
    p.console("clear @a")
    p.run(2)
    return out


def stabbed(p) -> list:
    out: list = []
    h = Fight(p)
    for name, what in (("its own sounds", "stick[piercing_weapon={sound:{sound_id:'probe:swish',range:20},hit_sound:'entity.pig.ambient'}]"),
                       ("it throws nobody back", "stick[piercing_weapon={deals_knockback:false}]"), ("none at all", "stick"),
                       ("a worn one", "stick[piercing_weapon={},weapon={item_damage_per_attack:3},max_stack_size=1,max_damage=20,damage=0]"),
                       ("a sword that stabs and hits no more", "iron_sword[piercing_weapon={}]"), ("a spear that is none", "iron_spear[!piercing_weapon]")):
        h.hold(what)
        for way, do in (("a stab", h.stab), ("a hit", h.attack)):
            h.stand()
            out.append((f"{way} with a stick, {name}", h.fought(do)))
            out.append((f"...{name}, {way}: where the pig is", {"moved": p.b.entities[h.prey()].pos[2] - h.z > 1.51}))
    # Off what it rides, only by one that says so.
    for off in ("false", "true"):
        h.stand()
        p.console(f"summon minecart {h.x} {h.y} {h.z + 1.5} {{Tags:[prey_cart]}}")
        p.console("ride @e[tag=prey,limit=1] mount @e[tag=prey_cart,limit=1]")
        h.hold(f"stick[piercing_weapon={{dismounts:{off}}}]")
        h.look(0.0, 5.0)
        p.run(30)
        h.stab()
        p.run(3)
        out.append((f"off its cart: {off}", {"sits": p.said(p.a, "execute as @e[tag=prey] on vehicle run data get entity @s Tags")}))
        p.console("kill @e[tag=prey_cart]")
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def charged(p) -> list:
    out: list = []
    h = Fight(p)

    def come(by: float, wait: int) -> None:
        """It is held up for so many ticks, and B comes nearer by so much in one."""
        h.use()
        p.run(wait)
        p.b.send("move_player_pos_rot", struct.pack(">dddffB", h.x, h.y, h.z + by, 0.0, 10.0, 1))
        p.run(1)
        p.b.send("client_tick_end")
    whole = "damage_conditions:{max_duration_ticks:1000}"
    for name, says, by, wait in (
            ("it hurts", whole, 0.5, 5), ("by ten times the speed", whole + ",damage_multiplier:10", 0.5, 5), ("by less than nothing", whole + ",damage_multiplier:-10", 0.5, 5),
            ("before its time", whole + ",delay_ticks:20", 0.5, 5), ("behind its time", "damage_conditions:{max_duration_ticks:3}", 0.5, 12),
            ("fast enough", "damage_conditions:{max_duration_ticks:1000,min_speed:9}", 0.5, 5), ("not fast enough", "damage_conditions:{max_duration_ticks:1000,min_speed:11}", 0.5, 5),
            ("against the other", "damage_conditions:{max_duration_ticks:1000,min_relative_speed:9}", 0.5, 5), ("it throws back alone", "knockback_conditions:{max_duration_ticks:1000}", 0.5, 5),
            ("nothing of all that", "", 0.5, 5), ("heard", whole + ",sound:{sound_id:'probe:hum',range:20},hit_sound:'entity.pig.ambient'", 0.5, 5)):
        h.stand(3.0)
        h.hold(f"stick[kinetic_weapon={{{says}}}]")
        p.run(2)
        facts = h.fought(lambda b=by, w=wait: come(b, w), 3)
        out.append((name, facts))
        h.let_go()
        p.b.send("move_player_pos", struct.pack(">dddB", h.x, h.y, h.z, 1))
        p.run(1)
        p.b.send("client_tick_end")
        p.run(1)
    # Again and again, as he stands: how many times in thirty ticks it touches one that comes by itself is what the ticks between are for.
    for between in (0, 5, 10, 25):
        h.stand(3.0)
        h.hold(f"stick[kinetic_weapon={{contact_cooldown_ticks:{between},damage_conditions:{{max_duration_ticks:1000}}}}]")
        h.use()
        hits = len(p.a.damage_events)
        p.run(30)
        out.append((f"{between} ticks between", {"hurt": len(p.a.damage_events) - hits}))
        h.let_go()
    h.hold("iron_spear[!kinetic_weapon]")
    out.append(("a spear that is none", h.fought(h.use, 5)))
    h.let_go()
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def blocked(p) -> list:
    out: list = []
    h = Bench(p)
    b = p.b
    worn = "max_stack_size=1,max_damage=60,damage=0"
    all_round = "damage_reductions:[{horizontal_blocking_angle:180,base:0,factor:0.5}]"
    for name, what in (
            ("nothing said", f"stick[blocks_attacks={{}},{worn}]"), ("half, from anywhere", f"stick[blocks_attacks={{{all_round}}},{worn}]"),
            ("two for anything, a half of falls", f"stick[blocks_attacks={{damage_reductions:[{{horizontal_blocking_angle:180,base:2,factor:0}},{{type:fall,horizontal_blocking_angle:180,base:0,factor:0.5}}]}},{worn}]"),
            ("less than nothing", f"stick[blocks_attacks={{damage_reductions:[{{horizontal_blocking_angle:180,base:-3,factor:1}}]}},{worn}]"),
            ("none at all", f"stick[blocks_attacks={{damage_reductions:[]}},{worn}]"),
            ("how it wears", f"stick[blocks_attacks={{{all_round},item_damage:{{threshold:2.5,base:1.5,factor:3}}}},{worn}]"),
            ("to its end", f"stick[blocks_attacks={{{all_round},item_damage:{{threshold:0,base:3e38,factor:1}},block_sound:'entity.pig.ambient'}},{worn}]"),
            ("what goes by it", f"stick[blocks_attacks={{{all_round},bypassed_by:'#is_fire'}},{worn}]"),
            ("heard", f"stick[blocks_attacks={{{all_round},block_sound:{{sound_id:'probe:clang',range:20}}}},{worn}]"),
            ("up in two seconds", f"stick[blocks_attacks={{{all_round},block_delay_seconds:2}},{worn}]"), ("a shield that is none", "shield[!blocks_attacks]"),
            ("an apple", f"apple[blocks_attacks={{{all_round}}},consumable={{consume_seconds:1000}},food={{nutrition:1,saturation:1,can_always_eat:true}}]"),
            ("a shield", "shield")):
        for kind in ("generic", "fall", "in_fire"):
            h.let_go()
            h.hold(what)
            p.console(f"effect give {b.name} instant_health 1 10 true")
            p.run(12)
            h.use()
            p.run(12)
            out.append((f"{name}: {kind}", h.facts(lambda k=kind: p.console(f"damage {b.name} 5 minecraft:{k}"), 2)))
            p.run(12)
    # Up in how many ticks: the first of twelve in which it takes anything.
    for seconds in ("0.024", "0.025", "0.1", "0.26"):
        h.let_go()
        h.hold(f"stick[blocks_attacks={{{all_round},block_delay_seconds:{seconds}}}]")
        p.run(2)
        h.use()
        lost = []
        for _ in range(8):
            p.console(f"effect give {b.name} instant_health 1 10 true")
            p.sync()
            was = b.health
            p.console(f"damage {b.name} 2 minecraft:out_of_world")
            p.sync()
            lost.append(round(was - b.health, 2))
            p.run(1)
        out.append((f"in {seconds} seconds", {"lost": lost}))
    h.let_go()
    # Put down by an axe, for twice as long, for half as long, and not at all; heard as it says.
    p.console(f"gamemode survival {p.a.name}")
    for scale, sound in ((2, ""), (0.5, ",disabled_sound:{sound_id:'probe:down'}"), (0, "")):
        h.hold(f"stick[blocks_attacks={{{all_round},disable_cooldown_scale:{scale}{sound}}}]")
        p.console(f"item replace entity {p.a.name} weapon.mainhand with iron_axe")
        p.console(f"effect give {b.name} instant_health 1 10 true")
        p.run(30)
        h.use()
        p.run(12)
        out.append((f"put down, times {scale}", h.facts(lambda: p.a.send_together(("attack", mc.varint(b.entity_id)), ("punch",)), 3)))
        h.let_go()
        p.run(210)
    p.console(f"gamemode creative {p.a.name}")
    p.console("clear @a")
    p.run(2)
    return out


def saved(p) -> list:
    out: list = []
    h = Bench(p)
    for name, what, where in (
            ("a stone that gives speed", "stone[death_protection={death_effects:[{type:apply_effects,effects:[{id:speed,duration:2000}]}]}] 2", "weapon.mainhand"),
            ("one that gives nothing", "stone[death_protection={}]", "weapon.offhand"),
            ("one that is heard, and clears", "stone[death_protection={death_effects:[{type:clear_all_effects},{type:play_sound,sound:'entity.pig.ambient'}]}]", "weapon.mainhand"),
            ("one that leaves a bowl", "stone[death_protection={},use_remainder={id:bowl},use_cooldown={seconds:5}]", "weapon.mainhand"),
            ("a totem that says it is another", "totem_of_undying[death_protection={}]", "weapon.offhand"), ("a totem", "totem_of_undying", "weapon.mainhand")):
        p.console(f"clear {p.b.name}")
        h.hold(what, where)
        p.run(22)
        out.append((name, h.facts(lambda: p.console(f"damage {p.b.name} 100"), 2)))
        p.console(f"effect clear {p.b.name}")
    # A mob that has one in its hand.
    x, y, z = p.at(2, 0, 2)
    p.console(f'summon pig {x} {y} {z} {{Tags:[kept],NoAI:1b,Silent:1b,equipment:{{mainhand:{{id:"minecraft:stone",count:2,components:{{death_protection:{{}}}}}}}}}}')
    for i in range(3):
        p.run(22)
        p.console("damage @e[tag=kept,limit=1] 100")
        p.run(2)
        out.append((f"a pig, {i + 1}", {"there": p.said(p.a, "data get entity @e[tag=kept,limit=1] Health"), "has": p.said(p.a, "data get entity @e[tag=kept,limit=1] equipment.mainhand.count")}))
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def mended(p) -> list:
    out: list = []
    h = Bench(p)
    x, y, z = p.at(1, 0, 1)
    p.console(f"setblock {x} {y} {z} anvil")
    p.console(f"gamemode creative {p.b.name}")
    for what, by in (("stick[repairable={items:dirt},max_stack_size=1,max_damage=100,damage=90]", "dirt 3"), ("stick[repairable={items:dirt},max_stack_size=1,max_damage=100,damage=90]", "iron_ingot 3"),
                     ("iron_sword[damage=200,repairable={items:[]}]", "iron_ingot 3"), ("iron_sword[damage=200,repairable={items:'#planks'}]", "oak_planks 2"),
                     ("iron_sword[damage=200,!repairable]", "iron_ingot 3"), ("iron_sword[damage=200]", "iron_ingot 3"), ("stick[repairable={items:dirt}]", "dirt")):
        p.console(f"clear {p.b.name}")
        h.hold(what, "hotbar.1")
        h.hold(by, "hotbar.2")
        p.b.send("set_carried_item", struct.pack(">h", 8))
        h.use_on((x, y, z))
        p.run(2)
        for slot in (31, 32):
            p.b.send("container_click", mc.varint(p.b.window["id"]) + mc.varint(p.b.state_id) + struct.pack(">hb", slot, 0) + mc.varint(1) + mc.varint(0) + b"\x00")
            p.run(1)
        out.append((f"{what} with {by}", {"on it": p.b.window["slots"][:3]}))
        p.b.send("container_close", mc.varint(p.b.window["id"]))
        p.b.window = p.b.cursor = None
        p.run(1)
    # The armor of a wolf that is his, in his hand.
    for says, by in (("repairable={items:stick},", "stick"), ("repairable={items:stick},", "armadillo_scute"), ("", "armadillo_scute")):
        p.console("kill @e[tag=mine]")
        comps = "repairable:{items:stick}," if says else ""
        p.console(f'summon wolf {x} {y} {z + 2} {{Tags:[mine],NoAI:1b,Silent:1b,Sitting:1b,equipment:{{body:{{id:"minecraft:wolf_armor",components:{{{comps}damage:40}}}}}}}}')
        p.console(f"data modify entity @e[tag=mine,limit=1] Owner set from entity {p.b.name} UUID")
        h.hold(f"{by} 3", "hotbar.8")
        p.run(2)
        wolf = max(eid for eid, e in p.b.entities.items() if e.type == mc.ENTITY_TYPE["kWolf"])
        p.b.send("interact", mc.interact(wolf))
        p.run(2)
        out.append((f"a wolf's armor that says {says or 'nothing'} with {by}", {"worn": p.said(p.a, "data get entity @e[tag=mine,limit=1] equipment.body.components.minecraft:damage")}))
    p.console(f"gamemode survival {p.b.name}")
    p.console(f"setblock {x} {y} {z} air")
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def hidden(p) -> list:
    out: list = []
    h = Bench(p)
    x, y, z = [int(v) for v in p.b.pos]
    p.console("time set midnight")
    p.console("difficulty easy")
    for where, what in (("armor.head", "stick[equippable={slot:head},mob_visibility={targeting_entity_types:zombie,visibility:0.25}]"), ("armor.head", "zombie_head"),
                        ("armor.head", "zombie_head[!mob_visibility]"), ("armor.head", "air"), ("armor.feet", "stick[equippable={slot:feet},mob_visibility={targeting_entity_types:'#zombies',visibility:0.25}]"),
                        ("weapon.mainhand", "stick[equippable={slot:head},mob_visibility={targeting_entity_types:zombie,visibility:0}]"),
                        ("armor.head", "stick[equippable={slot:head},mob_visibility={targeting_entity_types:skeleton,visibility:0}]")):
        # (A zombie looks for somebody over thirty-five blocks: over a quarter of them, over half of them.)
        for off in (6, 12, 20):
            p.console("kill @e[tag=eyes]")
            p.console(f"clear {p.b.name}")
            h.hold(what, where)
            p.console(f'summon zombie {x} {y} {z + off} {{Tags:[eyes],Silent:1b,PersistenceRequired:1b,attributes:[{{id:"movement_speed",base:0d}}]}}')
            p.run(60)
            zombie = max(eid for eid, e in p.a.entities.items() if e.type == mc.ENTITY_TYPE["kZombie"])
            data = p.a.entities[zombie].data
            out.append((f"{what} in {where}, {off} blocks", {"after him": bool(data.get(mc.MOB_DATA["kMobFlags"], (0, 0))[1] & 4)}))
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def swung(p) -> list:
    out: list = []
    h = Fight(p)
    x, y, z = p.at(1, 0, 2)
    own = "interact_animation={type:stab,duration:9}"

    def arm(do, ticks: int = 3) -> dict:
        facts = h.fought(do, ticks)
        return {"A sees": facts["A sees"], "B is told": facts["B is told of B"], "hurt by": facts["hurt by"], "its health": facts["its health"]}
    for name, what, do in (
            ("a punch", "stick[attack_animation={type:stab,duration:20}]", lambda: p.b.send("punch")), ("a hit", "stick[attack_animation={type:none,duration:3}]", h.attack),
            ("a stab", "iron_spear[attack_animation={duration:2}]", h.stab), ("a spear that says none", "iron_spear[!attack_animation]", h.stab),
            ("a snowball", f"snowball[{own}]", h.use), ("a hat", f"leather_helmet[{own}]", h.use), ("a stone", f"stone[{own}]", lambda: h.use_on((x, y - 1, z))),
            ("a stone that is eaten", f"stone[{own},consumable={{consume_seconds:0}}]", h.use), ("a bucket", f"water_bucket[{own}]", lambda: h.use(0, 0.0, 60.0)),
            ("a book", f"written_book[written_book_content={{title:x,author:y,pages:[]}},{own}]", h.use), ("a stick on nothing", f"stick[{own}]", h.use),
            ("a name", f"name_tag[custom_name=Pig,{own}]", lambda: p.b.send("interact", mc.interact(h.prey())))):
        h.hold(what)
        p.run(30)
        out.append((name, arm(do)))
    # A hit right behind a use, and one that has rested.
    for name, first in (("rested", lambda: None), ("behind a stone that is placed", lambda: h.use_on((x + 1, y - 1, z))), ("behind a hat", h.use)):
        what = "leather_helmet" if "hat" in name else "stone"
        h.stand()
        h.hold(what + "[attribute_modifiers=[{type:attack_damage,amount:9,operation:add_value,id:x,slot:mainhand}]] 1")
        p.run(30)

        def both(f=first) -> None:
            f()
            h.attack()
        out.append((f"a hit, {name}", arm(both)))
    p.console(f"fill {x - 1} {y} {z - 2} {x + 2} {y + 2} {z + 2} air")
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def composted(p) -> list:
    out: list = []
    h = Bench(p)
    x, y, z = p.at(1, 0, 1)
    for what in ("stone[compostable={layers:1}]", "stone[compostable={layers:3}]", "stone[compostable={layers:0}]", "stone[compostable={layers:-3}]", "stone[compostable={layers:2147483647}]",
                 "stone[compostable={layers:'compostable/low'}]", "stone[compostable={layers:'compostable/always_add_one'}]", "stone[compostable={layers:'probe:nothing'}]", "wheat_seeds[!compostable]"):
        for level in (0, 1, 5, 7):
            if level and "low" in what:         # (by a chance)
                continue
            p.console(f"setblock {x} {y} {z} composter[level={level}]")
            h.hold(f"{what} 5")
            facts = h.facts(lambda: h.use_on((x, y, z)), 2)
            now = [n for n in range(9) if any("conditional.pass" in str(m) for m in p.said(p.a, f"execute if block {x} {y} {z} composter[level={n}]"))]
            p.run(22)
            later = [n for n in range(9) if any("conditional.pass" in str(m) for m in p.said(p.a, f"execute if block {x} {y} {z} composter[level={n}]"))]
            out.append((f"{what} into {level}", {"level": now, "a second later": later, "has": facts["has"]}))
            p.console(f"setblock {x} {y} {z} air")
            p.console(f"setblock {x} {y + 1} {z} air")
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def burning(p) -> list:
    out: list = []
    x, y, z = p.at(1, 0, 1)
    keys = ("lit_time_remaining", "lit_total_time", "cooking_time_spent", "cooking_total_time", "speed_multiplier", "Items")
    for block in ("furnace", "smoker"):
        for name, comps in (("forty ticks, at once", "cooking_fuel:{burn_time:40,speed_multiplier:200f}"), ("forty ticks, half as fast", "cooking_fuel:{burn_time:40,speed_multiplier:0.5f}"),
                            ("by coal's name", 'cooking_fuel:{burn_time:"cooking/time_coal",speed_multiplier:"cooking/speed_default"}'), ("by names there are not", 'cooking_fuel:{burn_time:"probe:a",speed_multiplier:"probe:b"}'),
                            ("in no time", "cooking_fuel:{burn_time:0,speed_multiplier:4f}"), ("backwards", "cooking_fuel:{burn_time:-5,speed_multiplier:-4f}"),
                            ("for ever", "cooking_fuel:{burn_time:2147483647,speed_multiplier:1f}"), ("none", '"!cooking_fuel":{}'), ("nothing said", "rarity:epic")):
            p.console(f'setblock {x} {y} {z} {block}{{Items:[{{Slot:0b,id:"minecraft:potato",count:9}},{{Slot:1b,id:"minecraft:coal",count:5,components:{{{comps}}}}}]}}')
            for ticks in (1, 4, 40):
                p.run(ticks)
                out.append((f"{block}, {name}, {ticks} more", {k: p.said(p.a, f"data get block {x} {y} {z} {k}") for k in keys}))
            p.console(f"setblock {x} {y} {z} air")
    p.console("kill @e[type=!player]")
    p.run(2)
    return out


def brewed(p) -> list:
    out: list = []
    x, y, z = p.at(1, 0, 1)
    for name, comps in (("three, forty times as fast", "brewing_fuel:{uses:3,speed_multiplier:40f}"), ("one, half as fast", "brewing_fuel:{uses:1,speed_multiplier:0.5f}"), ("for nothing", "brewing_fuel:{uses:0,speed_multiplier:4f}"),
                        ("backwards", "brewing_fuel:{uses:-2,speed_multiplier:-4f}"), ("by names", 'brewing_fuel:{uses:"brewing/uses_default",speed_multiplier:"brewing/speed_default"}'),
                        ("by names there are not", 'brewing_fuel:{uses:"probe:a",speed_multiplier:"probe:b"}'), ("none", '"!brewing_fuel":{}'), ("nothing said", "rarity:epic")):
        p.console(f'setblock {x} {y} {z} brewing_stand{{Items:[{{Slot:0b,id:"minecraft:potion",count:1,components:{{potion_contents:{{potion:"water"}}}}}},{{Slot:3b,id:"minecraft:nether_wart",count:4}},'
                  f'{{Slot:4b,id:"minecraft:blaze_powder",count:5,components:{{{comps}}}}}]}}')
        for ticks in (1, 3, 12):
            p.run(ticks)
            out.append((f"{name}, {ticks} more", {k: p.said(p.a, f"data get block {x} {y} {z} {k}") for k in ("Fuel", "total_fuel", "speed_multiplier", "BrewTime", "Items")}))
        p.console(f"setblock {x} {y} {z} air")
    p.console("kill @e[type=!player]")
    p.run(2)
    return out


def allowed(p) -> list:
    out: list = []
    h = Bench(p)
    x, y, z = p.at(1, 0, 1)
    fast = "tool={rules:[],default_mining_speed:10000}"

    def there(at: tuple) -> list:
        return [b for b in ("air", "stone", "dirt", "oak_log", "chest", "tnt", "torch", "water", "lily_pad", "gold_block") if any("conditional.pass" in str(m) for m in p.said(p.a, "execute if block {} {} {} {}".format(*at, b)))]
    for mode in ("adventure", "spectator", "survival"):
        p.console(f"gamemode {mode} {p.b.name}")
        for block, says in (("stone", "can_break={blocks:stone}"), ("dirt", "can_break={blocks:stone}"), ("stone", "can_break={}"), ("stone", "can_place_on={blocks:stone}"), ("oak_log[axis=x]", "can_break={blocks:'#logs',state:{axis:x}}"),
                            ("oak_log[axis=y]", "can_break={blocks:'#logs',state:{axis:x}}"), ("chest{Items:[{Slot:0b,id:'minecraft:stone',count:1}]}", "can_break={nbt:{Items:[{id:'minecraft:stone'}]}}"),
                            ("chest", "can_break={nbt:{Items:[{id:'minecraft:stone'}]}}"), ("chest", "can_break={blocks:chest,components:{custom_name:x}}"), ("dirt", "can_break=[{blocks:stone},{blocks:dirt}]")):
            p.console(f"setblock {x} {y} {z} {block}")
            h.hold(f"stick[{fast},{says}]")
            h.seq += 1
            facts = h.facts(lambda: p.b.send("player_action", mc.varint(0) + mc.pack_block_pos(x, y, z) + bytes([1]) + mc.varint(h.seq)), 3)
            out.append((f"{mode}: {block.split('{')[0]} with {says}", {"left": there((x, y, z)), "has": facts["has"]}))
            p.b.send("player_action", mc.varint(1) + mc.pack_block_pos(x, y, z) + bytes([1]) + mc.varint(0))
            p.console(f"setblock {x} {y} {z} air")
            p.console("kill @e[type=item]")
        for what, on in (("torch[can_place_on={blocks:gold_block}]", "gold_block"), ("torch[can_place_on={blocks:gold_block}]", "stone"), ("torch", "gold_block"), ("torch[can_break={blocks:gold_block}]", "gold_block")):
            p.console(f"setblock {x} {y - 1} {z} {on}")
            h.hold(what)
            facts = h.facts(lambda: h.use_on((x, y - 1, z)), 2)
            out.append((f"{mode}: {what} on {on}", {"there": there((x, y, z)), "has": facts["has"]}))
            p.console(f"setblock {x} {y} {z} air")
        for says in ("can_place_on={blocks:tnt}", "can_break={blocks:tnt}"):
            p.console(f"setblock {x} {y} {z} tnt")
            h.hold(f"flint_and_steel[{says}]")
            facts = h.facts(lambda: h.use_on((x, y, z)), 2)
            out.append((f"{mode}: TNT, {says}", {"there": there((x, y, z)), "has": facts["has"], "A hears": facts["A hears"]}))
            p.console("kill @e[type=tnt]")
            p.console(f"setblock {x} {y} {z} air")
        p.console(f"setblock {x} {y - 1} {z} grass_block")
    p.console(f"gamemode survival {p.b.name}")
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def transformed(p) -> list:
    out: list = []
    h = Bench(p)
    x, y, z = p.at(1, 0, 1)
    worn = "max_stack_size=1,max_damage=10,damage=0"
    for what in (f"stick[block_transformer=axe,{worn}]", f"stick[block_transformer=hoe,{worn}]", f"stick[block_transformer=shovel,{worn}]", "iron_axe[block_transformer=hoe]", "iron_axe[!block_transformer]", "stone[block_transformer=axe]"):
        for block in ("oak_log[axis=x]", "dirt", "grass_block", "waxed_exposed_copper", "rooted_dirt"):
            p.console(f"setblock {x} {y} {z} {block}")
            h.hold(what)
            facts = h.facts(lambda: h.use_on((x, y, z)), 2)
            now = [b for b in ("oak_log", "stripped_oak_log", "dirt", "grass_block", "farmland", "dirt_path", "waxed_exposed_copper", "exposed_copper", "rooted_dirt")
                   if any("conditional.pass" in str(m) for m in p.said(p.a, f"execute if block {x} {y} {z} {b}"))]
            out.append((f"{what} on {block}", {"is": now, "A hears": facts["A hears"], "has": facts["has"]}))
            p.console(f"setblock {x} {y} {z} air")
            p.console(f"setblock {x} {y + 1} {z} air")
            p.console("kill @e[type=item]")
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def of_mobs(p) -> list:
    """What a mob uses keeps off what a player's would; and what else goes by the stack, wherever that is."""
    out: list = []
    h = Bench(p)
    x, y, z = [int(v) for v in p.b.pos]
    p.console("time set midnight")
    p.console("difficulty easy")
    p.console(f"effect give {p.b.name} resistance infinite 4 true")      # (its arrows)
    USES = mc.DATA["kLivingEntityFlags"]
    for name, what in (("a bow that blocks", "blocks_attacks:{block_sound:\"entity.pig.ambient\"}"), ("a bow", ""),
                       ("one that takes half, from anywhere", "blocks_attacks:{damage_reductions:[{horizontal_blocking_angle:180f,base:0f,factor:0.5f}],item_damage:{threshold:0f,base:9f,factor:1f}}"),
                       ("one that is up in an hour", "blocks_attacks:{block_delay_seconds:3600f}")):
        # (It goes about him as it shoots, or its head would be left where it was: RangedBowAttackGoal turns the rest of it. So before and behind are as it sees him.)
        for whence, how in (("from before", "mob_attack at ^ ^ ^5"), ("from behind", "mob_attack at ^ ^ ^-5"), ("with an axe", f"player_attack by {p.b.name}")):
            p.console("kill @e[tag=uses]")
            h.hold("iron_axe" if "axe" in whence else "air")
            p.console(f'summon skeleton {x} {y} {z + 8} {{Tags:[uses],Silent:1b,PersistenceRequired:1b,equipment:{{mainhand:{{id:"minecraft:bow",count:1,components:{{{what}}}}}}}}}')
            p.run(60)
            eid = max(e for e, it in p.a.entities.items() if it.type == mc.ENTITY_TYPE["kSkeleton"])
            uses = lambda: bool(p.a.entities[eid].data.get(USES, (0, 0))[1] & 1)
            for begun in (False, True):             # (as it begins to draw: it has twenty ticks to go)
                for _ in range(400):
                    if uses() == begun:
                        break
                    p.run(1)
            since = len(p.a.heard)
            p.console(f"execute as @e[tag=uses,limit=1] at @s facing entity {p.b.name} feet run damage @s 5 minecraft:{how}")
            p.run(1)
            out.append((f"{name}, {whence}", {"health": p.said(p.a, "data get entity @e[tag=uses,limit=1] Health"), "A hears": h.heard(p.a, since), "uses": uses(),
                                              "worn": p.said(p.a, "data get entity @e[tag=uses,limit=1] equipment.mainhand")}))
    p.console("kill @e[type=!player]")
    p.console(f"effect clear {p.b.name}")
    # A turtle's shell gives breath where it says it is worn.
    for where, slot in (("head", "head"), ("feet", "feet"), ("feet", "head"), ("chest", "chest")):
        p.console(f"clear {p.b.name}")
        p.run(2)
        p.console(f"effect clear {p.b.name}")
        p.run(1)
        out.append((f"a turtle's shell for the {slot} on the {where}", h.facts(lambda w=where, s=slot: h.hold(f"turtle_helmet[equippable={{slot:{s}}}]", f"armor.{w}"), 3)))
    p.console(f"clear {p.b.name}")
    p.run(2)
    p.console(f"effect clear {p.b.name}")
    # The hand whose last one was put down, and what is left of one that was.
    x, y, z = p.at(1, 0, 2)
    arms = lambda since: once([e[2] for e in p.a.entity_log[since:] if e[0] == "swing_animation" and e[1] == p.b.entity_id])
    p.console(f"clear {p.b.name}")
    p.console(f"setblock {x + 1} {y} {z} lever[face=floor]")
    h.hold("torch[interact_animation={type:stab,duration:20}]")
    p.run(30)
    for name, at in (("the last torch is put down", (x, y - 1, z)), ("a lever, with that hand", (x + 1, y, z))):
        since = len(p.a.entity_log)
        h.use_on(at)
        p.run(25)
        out.append((name, {"A sees": arms(since), "has": [[i, s] for i, s in enumerate(p.b.slots) if s]}))
    for name, what in (("a stone that leaves a bowl", "stone[use_remainder={id:bowl}] 2"), ("the last of them", "stone[use_remainder={id:bowl}]")):
        p.console(f"setblock {x} {y} {z} air")
        p.console(f"clear {p.b.name}")
        h.hold(what)
        out.append((f"{name} is put down", h.facts(lambda: h.use_on((x, y - 1, z)), 3)))
    p.console(f"clear {p.b.name}")
    p.console(f"fill {x} {y} {z} {x + 1} {y} {z} air")
    p.console(f"summon pig {x} {y} {z} {{Tags:[fed],NoAI:1b,Silent:1b}}")
    h.hold("carrot[use_remainder={id:bowl}] 2")
    p.run(3)
    pig = max(e for e, it in p.b.entities.items() if it.type == mc.ENTITY_TYPE["kPig"])
    for i in range(2):
        out.append((f"a pig is fed, {i + 1}", h.facts(lambda: p.b.send("interact", mc.interact(pig)), 3)))
    p.console("kill @e[type=!player]")
    p.console("clear @a")
    p.run(2)
    return out


def record(p) -> dict:
    parts = {"components_eaten": eaten, "components_worn": worn, "components_mined": mined, "components_burnt": burnt, "components_waited": waited, "components_weapon": armed, "components_damage_type": typed, "components_reach": reached, "components_stab": stabbed, "components_charge": charged, "components_block": blocked, "components_saved": saved, "components_mended": mended, "components_hidden": hidden, "components_swung": swung, "components_composted": composted, "components_burning": burning, "components_brewed": brewed, "components_allowed": allowed, "components_transformed": transformed, "components_mobs": of_mobs}
    Bench.home = tuple(p.b.pos)
    out = {part: play(p) for part, play in parts.items() if not p.only or part in p.only}
    p.console("gamerule natural_health_regeneration true")
    p.console("gamerule mob_drops true")
    return out
