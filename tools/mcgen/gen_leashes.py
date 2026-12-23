# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: who can be put on a lead, and how it is led (docs/conventions/leashes.md).

Emitted file:
  leashes.hpp  kRows: per entity type whether it is a Leashable, what its class says of being put on a lead, how far the lead
               lets it go before it pulls and before it snaps, how fast it follows, and which of the ways a class may differ it has.

What a class says in code is a word of the tables below, and is held to that code: every entity class of the jar that declares
one of METHODS is in the table of that method with what its body returns, or the generator stops - a class that is new, or says
something it did not, has to be read (`mcgen.py pseudo`) before it is entered.
"""
from __future__ import annotations

import re
import zipfile

import mcgen
import pseudo
from mcgen import die, jar_for

# ---- canBeLeashed (Leashable's: yes; Mob's: "!(this instanceof Enemy)"): the class nearest to the type has the word.
CAN = {
    "Mob": ("kCanNoEnemy", "this instanceof Enemy"),
    "TamableAnimal": ("kCanAlways", "return 1;"),
    "AmbientCreature": ("kCanNever", "return 0;"),
    "WaterAnimal": ("kCanNever", "return 0;"),
    "AgeableWaterCreature": ("kCanNever", "return 0;"),
    "AbstractVillager": ("kCanNever", "return 0;"),
    "Turtle": ("kCanNever", "return 0;"),
    "Panda": ("kCanNever", "return 0;"),
    "Axolotl": ("kCanAlways", "return 1;"),
    "Dolphin": ("kCanAlways", "return 1;"),
    "Squid": ("kCanAlways", "return 1;"),
    "Hoglin": ("kCanAlways", "return 1;"),
    "Zoglin": ("kCanAlways", "return 1;"),
    "Wolf": ("kCanUnlessAngry", "this.isAngry()"),
    "Nautilus": ("kCanUnlessAngry", "this.isAggravated()"),             # (ClassHooks::can_be_leashed, of both)
    "ZombieNautilus": ("kCanUnlessAngry", "this.isAggravated()"),       # ...nor while a mob rides it (isMobControlled)
    "CamelHusk": ("kCanUnlessMobRides", "this.isMobControlled()"),
    "ZombieHorse": ("kCanUnlessMobRides", "this.isMobControlled()"),    # ...but one that is tamed always
    "SulfurCube": ("kCanWithBody", "return this.hasBodyItem();"),
}
# ---- leashElasticDistance and leashSnapDistance (Leashable's: 6 and 12), followLeashSpeed (PathfinderMob's: 1)
ELASTIC = {"Ghast": 10.0, "HappyGhast": 10.0}
SNAP = {"Ghast": 16.0, "HappyGhast": 16.0}
FOLLOW = {"Llama": 2.0}
# ---- the yes and no of the rest: (what the method is when no class says otherwise, {class: its word})
STAYS_CLOSE = {"Allay": 0, "HappyGhast": 0}                                       # shouldStayCloseToLeashHolder: 1
QUAD = {"AbstractHorse": 1, "Llama": 0, "Sniffer": 1, "AbstractBoat": 1}          # supportQuadLeash: 0
QUAD_HOLDER = {"Ghast": 1, "HappyGhast": 1}                                       # supportQuadLeashAsHolder: 0
RETURNS = {"leashElasticDistance": ELASTIC, "leashSnapDistance": SNAP, "followLeashSpeed": FOLLOW,
           "shouldStayCloseToLeashHolder": STAYS_CLOSE, "supportQuadLeash": QUAD, "supportQuadLeashAsHolder": QUAD_HOLDER}
# ---- the methods that do something, and who declares them beside Leashable, Entity, Mob and PathfinderMob: each is
# server/entities/leashes.cpp's, or named there as what is not done.
DOES = {
    "onElasticLeashPull": {"AbstractHorse", "Camel", "HappyGhast"},
    "notifyLeashHolder": {"HappyGhast"},
    "notifyLeasheeRemoved": {"LeashFenceKnotEntity"},
    "setLeashData": {"AbstractBoat", "Rabbit"},     # (a rabbit's: its client's animation)
    "getLeashData": {"AbstractBoat"},
    "closeRangeLeashBehaviour": set(), "whenLeashedTo": set(), "leashTooFarBehaviour": set(), "checkElasticInteractions": set(),
    "onLeashRemoved": set(), "canHaveALeashAttachedTo": set(), "leashDistanceTo": set(), "dropLeash": set(), "removeLeash": set(),
}
OWN = {"Entity", "Leashable", "Mob", "PathfinderMob"}
METHODS = {"canBeLeashed", *RETURNS, *DOES}

WORDS = ["kCanNever", "kCanAlways", "kCanNoEnemy", "kCanUnlessAngry", "kCanUnlessMobRides", "kCanWithBody"]


def _read(version: str) -> tuple[dict[str, dict[str, str]], set[str]]:
    """({method: {the entity class that declares it: its body}}, the classes that say they are an Enemy)."""
    out: dict[str, dict[str, str]] = {m: {} for m in METHODS}
    enemies, named = set(), []
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        for n in sorted(z.namelist()):
            if re.match(r"net/minecraft/world/entity/[\w/$]+\.class$", n):
                code = z.read(n)
                if any(m.encode() in code for m in METHODS) or b"net/minecraft/world/entity/monster/Enemy" in code:
                    named.append(n[:-6].replace("/", "."))
    for fq in named:
        cls = fq.rsplit(".", 1)[1]
        method = None
        for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [fq]), None, fields=False).splitlines():
            if re.match(r"^\S.*\bclass ", line) and re.search(r" implements .*\bEnemy\b", line):
                enemies.add(cls)
            m = re.match(r"^  (?! )(?:[\w.$<>\[\]?,& ]+ )?([\w$<>]+)\(.*\)(?: throws [\w, ]+)?(?: \{|;)$", line)
            if m:
                method = m.group(1) if m.group(1) in out else None
                if method:
                    out[method].setdefault(cls, "")
            elif method:
                out[method][cls] += line + "\n"
    return out, enemies


def emit(hdr: str, version: str, game: dict, entity_ids: dict[str, int], block_ids: dict[str, int], fences: list[int], cdouble) -> str:
    types = game["entities"]["types"]
    # LeadItem.useOn and LeashFenceKnotEntity.survives ask for BlockTags.FENCES, FenceBlock.useWithoutItem is one: the same here.
    of_class = {block_ids[name] for name, b in game["blocks"].items() if "FenceBlock" in b["class"]}
    if of_class != set(fences):
        die("gen_leashes: #minecraft:fences is not what is a FenceBlock: Game::is_fence takes one for the other")
    declared, enemies = _read(version)
    problems = []

    def held(method: str, entered: set[str]) -> None:
        has = set(declared[method]) - OWN
        if has != entered:
            problems.append(f"{method}: declared by {sorted(has - entered)} and not entered, entered of {sorted(entered - has)} and not declared")

    held("canBeLeashed", set(CAN) - OWN)
    for cls, (_, says) in CAN.items():
        if says not in declared["canBeLeashed"].get(cls, ""):
            problems.append(f"{cls}.canBeLeashed does not say `{says}`")
    for method, table in RETURNS.items():
        held(method, set(table))
        for cls, value in table.items():
            says = f"return {cdouble(value)}d;" if isinstance(value, float) else f"return {value};"
            if says not in declared[method].get(cls, ""):
                problems.append(f"{cls}.{method} does not say `{says}`")
    for method, classes in DOES.items():
        held(method, classes)
    for cls, method, says in [("Leashable", "leashElasticDistance", "return 6.0d;"), ("Leashable", "leashSnapDistance", "return 12.0d;"),
                              ("PathfinderMob", "followLeashSpeed", "return 1;"), ("PathfinderMob", "shouldStayCloseToLeashHolder", "return 1;"),
                              ("Leashable", "supportQuadLeash", "return 0;"), ("Entity", "supportQuadLeashAsHolder", "return 0;")]:
        if says not in declared[method].get(cls, ""):
            problems.append(f"{cls}.{method} does not say `{says}`")
    if problems:
        die("gen_leashes: what a class says of a lead is not what was read (mcgen.py pseudo; then its tables):\n       " +
            "\n       ".join(problems))

    nearest = lambda chain, table, other: next((table[c] for c in chain if c in table), other)     # noqa: E731
    rows = {}
    for t in types:
        chain, name = t["class"], t["name"].split(":", 1)[1]
        leashable = "Mob" in chain or "AbstractBoat" in chain
        can = nearest(chain, CAN, ("kCanAlways", ""))[0] if leashable else "kCanNever"
        if can == "kCanNoEnemy":
            can = "kCanNever" if set(chain) & enemies else "kCanAlways"
        flags = []
        if leashable:
            flags.append("kLeashable")
        if "Mob" in chain:
            flags.append("kMob")
        if "PathfinderMob" in chain:
            flags.append("kPathfinder")
            if nearest(chain, STAYS_CLOSE, 1):
                flags.append("kStaysClose")
        if leashable and nearest(chain, QUAD, 0):
            flags.append("kQuad")
        if nearest(chain, QUAD_HOLDER, 0):
            flags.append("kQuadHolder")
        rows[entity_ids[name]] = (f"    {{{can}, {' | '.join(flags) or '0'}, {cdouble(nearest(chain, ELASTIC, 6.0))}, "
                                  f"{cdouble(nearest(chain, SNAP, 12.0))}, {cdouble(nearest(chain, FOLLOW, 1.0))}}},  // {name}\n")
    if sorted(rows) != list(range(len(entity_ids))):
        die("gamedata/entities.json does not list every entity type")

    o = [hdr, "\n// Who can be put on a lead, and how it is led (tools/mcgen/gen_leashes.py; docs/conventions/leashes.md).\n"
         "namespace proto::gen::leashes {\n\n"
         "// Leashable.canBeLeashed, by class: never, always - or unless it is angry (Wolf.isAngry, AbstractNautilus.isAggravated), unless\n"
         "// a mob rides it (isMobControlled), only with something in its body's slot (SulfurCube.hasBodyItem).\n"]
    words = [w for w in WORDS if w != "kCanNoEnemy"]
    o += [f"inline constexpr unsigned char {w} = {i};\n" for i, w in enumerate(words)]
    o.append("\n// Row::flags. kLeashable: a lead may hold it, whatever `can` says (a tag's does); kMob: a Mob, whose goals a lead that snaps\n"
             "// stops for a moment; kPathfinder: a PathfinderMob, which has the holder for its home; kStaysClose: ...and walks after it\n"
             "// (shouldStayCloseToLeashHolder); kQuad: four leads hold it where its holder can hold four (supportQuadLeash),\n"
             "// kQuadHolder: which it can (supportQuadLeashAsHolder).\n")
    o += [f"inline constexpr unsigned char {w} = {1 << i};\n"
          for i, w in enumerate(["kLeashable", "kMob", "kPathfinder", "kStaysClose", "kQuad", "kQuadHolder"])]
    o.append("""
struct Row {
    unsigned char can;    // kCan*
    unsigned char flags;
    double elastic;       // leashElasticDistance: how long the lead is before it pulls
    double snap;          // leashSnapDistance: how far apart the two may be
    double follow;        // followLeashSpeed: the speed modifier it walks after its holder with
};
""")
    o.append(f"\ninline constexpr Row kRows[{len(rows)}] = {{\n" + "".join(rows[i] for i in range(len(rows))) + "};\n\n"
             "}  // namespace proto::gen::leashes\n")
    return "".join(o)
