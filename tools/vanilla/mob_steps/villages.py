# SPDX-License-Identifier: GPL-3.0-or-later
"""Villages (docs/conventions/villages.md): what `/locate poi` answers of the blocks of the plot, held or not, and of what is no type or
no tag; and that a zombie goes about by night where a villager has taken a bed - which needs the villager's mind -, and not where none has.
When it sets out is drawn: what is compared is whether it did."""
import mcproto as mc

PARTS = {"village"}


def record(p) -> dict:
    lock, a, w, at = p.lock, p.a, p.w, p.at
    out: list = []
    x, y, z = w((8, 0, 8))

    def begin(time: int = 1000) -> None:
        p.away()
        p.clear_plot()
        for line in ("difficulty normal", f"time set {time}", "weather clear", f"gamemode creative {p.name_b}",
                     "tp %s %r %d %r" % (p.name_b, *p.park)):
            lock.console(line)
        lock.sync()
        a.absorb()

    def put(local: tuple, block: str) -> None:
        lock.console(f"setblock {at(local)} minecraft:{block}")

    def located(what: str, local: tuple = (8, 0, 8)) -> list:
        """What an operator is answered who asks from a block of the plot. (The coordinates of the answer are of the world: from there.)"""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(f"execute positioned {at(local)} run locate poi {what}"))
        lock.sync()
        said = [mc.Reader(bytes.fromhex(data)).nbt() for kind, data in a.log[mark:] if kind == "system_chat"]
        lines = []
        for line in said:
            if isinstance(line, dict) and line.get("translate") == "commands.locate.poi.success":
                name, place, distance = line["with"]
                (cx, cy, cz) = place["with"][0]["with"]
                lines.append((name, cx - x, cy, cz - z, distance, place.get("color"), place["click_event"]["action"]))
            else:
                lines.append(str(line))
        return lines

    # ---- /locate poi
    begin()
    put((11, 0, 12), "red_bed[part=head]")
    put((3, 0, 8), "red_bed[part=foot]")            # (a foot is none)
    put((8, 6, 8), "bell[attachment=ceiling]")       # (six off, and the bed five)
    put((2, 0, 8), "lodestone")
    put((12, 0, 5), "water_cauldron[level=1]")
    lock.run(1)
    for what in ("home", "minecraft:meeting", "lodestone", "leatherworker", "#village", "#acquirable_job_site"):
        out.append((f"where the nearest {what} is", {"said": located(what)}))
    put((12, 0, 5), "cauldron")                     # the same type of another state...
    put((11, 0, 12), "air")
    put((8, 6, 8), "loom")
    lock.run(1)
    out.append(("where a leatherworker's is once it is empty", {"said": located("leatherworker")}))
    out.append(("where the nearest of a village is once a bed is gone", {"said": located("#village")}))
    for what in ("village", "#home", "nowhere:none", "#nowhere:none", "#a:b:c"):
        out.append((f"/locate poi {what}", {"said": located(what)}))

    # ---- a villager's bed makes a village
    begin(time=18000)
    put((8, 0, 9), "red_bed[facing=north,part=foot]")
    put((8, 0, 8), "red_bed[facing=north,part=head]")
    p.summon_even("villager", x + 0.5, float(y), z + 2.5)
    lock.run(200)
    # (The zombie would be after the villager, and go nowhere else: one that looks no block far is after nobody.)
    eid, tag = p.summon_even("zombie", x - 5.5, float(y), z + 0.5, ',attributes:[{id:"minecraft:follow_range",base:0d}]')
    lock.run(200)
    a.absorb()
    out.append(("a zombie by night where a villager has a bed", {"goes through": a.started.get((eid, "MoveThroughVillageGoal"), 0) > 0}))
    begin(time=18000)
    eid, tag = p.summon_even("zombie", x - 5.5, float(y), z + 0.5, ',attributes:[{id:"minecraft:follow_range",base:0d}]')
    lock.run(200)
    a.absorb()
    out.append(("a zombie by night where none has", {"goes through": a.started.get((eid, "MoveThroughVillageGoal"), 0) > 0}))
    p.away()
    p.clear_plot()
    lock.console("time set 1000")
    lock.sync()
    return {"village": out}
