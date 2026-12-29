# SPDX-License-Identifier: GPL-3.0-or-later
"""Who comes by itself where it is cold: `compare.py mob_probe -k cold_spawns`.

Monster.checkColdVariantSpawnRules, of a stray and a frostbite: on frozen peaks and on a snowy plain by night, on open ground, under a roof
and in a drift of powder snow; and in ice caves, whose biome is of #spawns_cold_variants_underground. Who comes is drawn: of each kind the
step says whether it came at all where some dozens would have; the counts are printed (`--keep`: mob_probe.<server>.out), to be compared by eye."""
import mcproto as mc

PARTS = {"cold_spawns"}

KINDS = ("stray", "frostbite", "skeleton", "zombie", "creeper", "spider")
ROUNDS, TICKS = 60, 10


def record(p) -> dict:
    lock, a, b = p.lock, p.a, p.b
    out = []
    cx, cz = ((p.ox >> 4) + 40) * 16 + 8, (p.oz >> 4) * 16 + 8      # B, in the middle of a chunk far from the plots
    x0, z0, x1, z1 = cx - 72, cz - 72, cx + 71, cz + 71              # nine chunks by nine

    def said(line: str) -> dict:
        """What A is answered."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(line))
        for _ in range(10):
            lock.sync()
            for kind, data in a.log[mark:]:
                if kind == "system_chat":
                    got = mc.Reader(bytes.fromhex(data)).nbt()
                    if isinstance(got, dict) and got.get("translate") != "chat.type.admin":     # (what the console typed, told an operator)
                        return got
        raise SystemExit(f"no answer to {line}")

    p.away()
    lock.console("scoreboard objectives add cold dummy")
    lock.console(f"gamemode creative {p.name_b}")
    lock.console(f"tp {p.name_b} {cx + 0.5!r} -60 {cz + 0.5!r}")
    lock.console(f"forceload add {x0} {z0} {x1} {z1}")
    for _ in range(400):        # (they are made by workers: until the last corner is there)
        if all(said(f"execute if block {x} -61 {z} minecraft:grass_block").get("translate") == "commands.execute.conditional.pass"
               for x, z in ((x0, z0), (x0, z1), (x1, z0), (x1, z1))):
            break
    else:
        raise SystemExit("the chunks about B never came")
    # West of B a roof, five blocks up; to the north-east a drift, two deep; to the south-east nothing. Nobody comes within 24 blocks of B.
    lock.console(f"fill {x0} -55 {z0} {cx - 9} -55 {z1} minecraft:stone")
    lock.console(f"fill {cx + 8} -60 {z0} {x1} -59 {cz - 1} minecraft:powder_snow")
    lock.sync()
    # (Well within each: a biome's edge is drawn, and a mob may have gone a step.)
    PLACES = {"on open ground": (cx + 13, cz + 6, x1 - 6, z1 - 6), "under the roof": (x0 + 6, z0 + 6, cx - 15, z1 - 6),
              "in the drift": (cx + 13, z0 + 6, x1 - 6, cz - 7)}
    lock.console("gamerule minecraft:spawn_mobs true")
    for biome in ("frozen_peaks", "snowy_plains", "ice_caves"):
        for x in range(x0, x1, 48):
            for z in range(z0, z1, 36):
                got = said(f"fillbiome {x} -64 {z} {x + 47} -49 {z + 35} minecraft:{biome}")
                if not got.get("translate", "").startswith("commands.fillbiome.success"):
                    raise SystemExit(f"fillbiome: {got}")
        lock.console("time set 18000")
        lock.console("scoreboard players reset * cold")
        for _ in range(ROUNDS):
            # (Peace takes them all, and leaves nothing lying. Whether monsters come is asked of the rule as the difficulty is set.)
            lock.console("difficulty peaceful")
            lock.run(1)
            lock.console("difficulty normal")
            lock.run(TICKS)
            for place, (xa, za, xb, zb) in PLACES.items():
                for kind in KINDS:
                    lock.console(f"execute as @e[type=minecraft:{kind},x={xa},y=-60,z={za},dx={xb - xa},dy=1,dz={zb - za}] run "
                                 f"scoreboard players add #{kind}.{place.replace(' ', '_')} cold 1")
            lock.sync()
        for place in PLACES:
            counts = {}
            for kind in KINDS:
                got = said(f"scoreboard players get #{kind}.{place.replace(' ', '_')} cold")
                counts[kind] = got["with"][1] if got.get("translate") == "commands.scoreboard.players.get.success" else 0
            print(f"cold_spawns: {biome}, {place}: {counts}")
            out.append((f"who comes {place} of {biome}", {kind: "comes" if n else "never" for kind, n in counts.items()}))
    lock.console("gamerule minecraft:spawn_mobs false")
    lock.console("difficulty peaceful")
    lock.run(1)
    lock.console("forceload remove all")
    lock.console("scoreboard objectives remove cold")
    lock.console("tp %s %r %d %r" % (p.name_b, *p.park))
    lock.sync()
    a.absorb()
    b.absorb()
    return {"cold_spawns": out}
