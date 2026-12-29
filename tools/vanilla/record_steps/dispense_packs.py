# SPDX-License-Identifier: GPL-3.0-or-later
"""What packs say of dispensers and of how blocks sound (docs/conventions/redstone.md, "What a dispenser does"; data-packs.md): the lists a stack names, or has
written out, and a set of the jar's that is another now. (That a client is told of both kinds: login_told.)

    tools/vanilla/compare.py records_probe -k dispense_of_packs --pack tools/vanilla/packs/once"""
import mcproto as mc

PARTS = {"dispense_of_packs"}
SOUNDS = {number: name for name, number in mc.SOUND.items()}
SLOW, PLACED, NOTHING = (f'"minecraft:dispense_behavior":"probe_dispense:{name}"' for name in ("slow", "placed", "nothing"))
OWN = '"minecraft:dispense_behavior":[{type:"minecraft:grow_plant"},{type:"minecraft:drop_item"}]'
# What is in the dispenser, with which list, what stands before it, and what then does.
SHOTS = (("a snowball that goes as the pack says", "snowball", SLOW, "air", "air"), ("a stick by the same list: no boat, and nothing that flies", "stick", SLOW, "air", "air"),
         ("a stone that is placed", "stone", PLACED, "air", "stone"), ("...where one stands: it is dropped", "stone", PLACED, "stone", "stone"),
         ("a stick that waxes copper", "stick", PLACED, "copper_block", "waxed_copper_block"), ("stairs: turned the dispenser's way", "oak_stairs", PLACED, "air", "oak_stairs[facing=east,half=bottom]"),
         ("a slab onto a slab", "oak_slab", PLACED, "oak_slab", "oak_slab[type=double]"), ("a chest with a name", "chest", PLACED + ',"minecraft:custom_name":"Box"', "air", "chest[facing=west]"),
         ("netherrack, which sounds as the pack says", "netherrack", PLACED, "air", "netherrack"), ("an arrow with a list of nothing", "arrow", NOTHING, "air", "air"),
         ("a stone with a list of its own, before wheat", "stone", OWN, "wheat[age=7]", "wheat[age=7]"))


def record(p) -> dict:
    out = p.steps("dispense_of_packs")
    b = p.b
    gun, front, power, under = (4, 0, 0), (5, 0, 0), (4, 0, 1), (5, -1, 0)
    x, y, z = p.at(*gun)
    for name, item, says, before, then in SHOTS:
        for pos in (power, gun, front):
            p.console(f"setblock {p.w(*pos)} air")
        p.console("kill @e[type=!player]")
        p.run(2)
        p.console(f"setblock {p.w(*under)} {'farmland' if 'wheat' in before else 'grass_block'}")
        p.console(f"setblock {p.w(*front)} {before}")
        p.console(f'setblock {p.w(*gun)} dispenser[facing=east]{{Items:[{{Slot:0b,id:"minecraft:{item}",count:2,components:{{{says}}}}}]}}')
        p.sync()
        levels, sounds, there = len(b.level_events), len(b.heard), set(b.entities)
        p.console(f"setblock {p.w(*power)} redstone_block")
        p.run(4)
        p.sync()
        made = [e for eid, e in b.entities.items() if eid not in there]
        flies = [e for e in made if e.type != mc.ENTITY_TYPE["kItem"]]
        out.append((name, {
            "events": [(e[0], tuple(c - o for c, o in zip(e[1], (x, y, z))), e[2]) for e in b.level_events[levels:]],
            "heard": [(SOUNDS.get(s[0], str(s[0])), s[1], tuple(round(c - o, 3) for c, o in zip(s[2], (x, y, z))), round(s[3], 3), round(s[4], 3)) for s in b.heard[sounds:]],
            "flies": [(e.type, tuple(round(c - o, 3) for c, o in zip(e.spawned[0], (x, y, z))), tuple(round(v, 3) for v in e.spawned[1])) for e in flies],
            "items": len(made) - len(flies),
            "before it": p.said(p.a, f"execute if block {p.w(*front)} {then}"),
            "holds": p.said(p.a, f"data get block {p.w(*gun)} Items[0].count"),
        }))
    return {"dispense_of_packs": out}
