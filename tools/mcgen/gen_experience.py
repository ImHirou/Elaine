# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: where experience comes from - what a mob that dies leaves, what a block that breaks gives.

Emitted file:
  experience.hpp   kReward: per entity type what LivingEntity.getBaseExperienceReward answers - a kind and a
                   number; kBlocks: the blocks whose spawnAfterBreak drops experience, each with the range it
                   is drawn from.

A mob's reward is Mob.xpReward - a field its class's constructor sets - unless a class on the way has a
getBaseExperienceReward of its own. Which classes do either is read off the jar and held to the tables below:
a class that appears, disappears or sets another number stops the generator. What a class computes from its state
(a slime's size, a baby) is entered as the smallest, or the grown one, has it, with the reason beside it.

(What an enchantment does to either - silk touch, mending - is with the other effects of enchantments: gen_mining.py.)
"""
from __future__ import annotations

import re
import zipfile

import mcgen
from mcgen import die

# Mob.xpReward as the class's constructor sets it. The class nearest the entity's own counts (a constructor
# runs after its superclass's).
XP_REWARD = {
    "Monster": 5, "WitherBoss": 50, "Blaze": 10, "Endermite": 3, "Ghast": 5, "Guardian": 10, "Phantom": 5, "Ravager": 20,
    "Shulker": 5, "Vex": 3, "Zoglin": 5, "Breeze": 10, "Creaking": 0, "Hoglin": 5, "Evoker": 10, "Illusioner": 5, "Piglin": 5,
    "PiglinBrute": 20, "Warden": 5,
}
# ...and where it is no constant: "xpReward = actualSize" of a cube - the smallest's, to which its own code adds what it is
# larger (ClassHooks::experience: server/mobs/mob_cubes.cpp).
XP_REWARD_BY_HAND = {"Slime": 1, "MagmaCube": 1}
# ...and the classes that set it again later: a hoglin that is a baby (3: Game::experience_reward asks its age), a
# zombie that is one (two and a half times its own, as it is asked).
XP_REWARD_ALSO = {"Hoglin", "Zombie"}
# The classes with a getBaseExperienceReward of their own, and what each answers:
#   kFixed    Mob's: xpReward, and - where that is more than nothing - one to three more for each thing it wears
#             or holds that it might drop (EquipmentSlot.canIncreaseExperience: all but a saddle)
#   kPlain    xpReward and no more (Hoglin, Piglin)
#   kAnimal   "1 + random.nextInt(3)"
#   kCube     SulfurCube's: "isBaby() ? 0 : 1 + random.nextInt(2)"
#   None      as its superclass: Chicken (10 for a jockey: Game::experience_reward), Zombie (a baby's is two and a
#             half times as much: there are no babies here), LivingEntity (nothing), Player (the game's own:
#             server/entities/experience.hpp)
REWARD_KINDS = ["kNone", "kFixed", "kPlain", "kAnimal", "kCube"]
REWARD_METHOD = {
    "LivingEntity": "kNone", "Mob": "kFixed", "Animal": "kAnimal", "WaterAnimal": "kAnimal", "AgeableWaterCreature": "kAnimal",
    "SulfurCube": "kCube", "Hoglin": "kPlain", "Piglin": "kPlain", "Chicken": None, "Zombie": None, "Player": "kNone",
}
# LivingEntity.shouldDropExperience ("!isBaby()") and the classes with their own: a monster and a hoglin leave
# theirs as babies too (Game::should_drop_experience), a tadpole never.
SHOULD_DROP = {"LivingEntity": True, "Monster": True, "Hoglin": True, "Tadpole": False}

# The classes whose spawnAfterBreak drops experience (Block.tryDropExperience over a range - which an enchantment
# of the tool may change, EnchantmentHelper.processBlockExperience - or, of a spawner, popExperience of a sum
# of its own), and where the range is: a field of the block, or the constants in the method.
BLOCK_KINDS = ["kRange", "kSpawner"]
XP_BLOCKS = {
    "DropExperienceBlock": "xpRange",       # tryDropExperience(level, pos, tool, this.xpRange)
    "SculkCatalystBlock": "xpRange",
    "RedStoneOreBlock": (1, 5),             # UniformInt.of(1, 5)
    "SculkSensorBlock": (5, 5),             # ConstantInt.of(5)
    "SculkShriekerBlock": (5, 5),
    "SpawnerBlock": "spawner",              # popExperience(level, pos, 15 + random.nextInt(15) + random.nextInt(15))
}
# What the methods have to read as for the constants above to be theirs (tools/mcgen/pseudo.py).
XP_BLOCK_READS = {
    "DropExperienceBlock": "this.tryDropExperience(level, pos, tool, this.xpRange)",
    "SculkCatalystBlock": "this.tryDropExperience(level, pos, tool, this.xpRange)",
    "RedStoneOreBlock": "this.tryDropExperience(level, pos, tool, UniformInt.of(1, 5))",
    "SculkSensorBlock": "this.tryDropExperience(level, pos, tool, ConstantInt.of(5))",
    "SculkShriekerBlock": "this.tryDropExperience(level, pos, tool, ConstantInt.of(5))",
    "SpawnerBlock": "magicCount = (15 + random.nextInt(15)) + random.nextInt(15)",
}
# ...and the classes whose spawnAfterBreak does something else (gen_mining.MINING_HOOKS has it).
OTHER_SPAWN_AFTER_BREAK = {"InfestedBlock"}


def _declaring(version: str, prefix: str, needles: tuple[bytes, ...]) -> list[str]:
    """The classes under `prefix` whose bytes name any of `needles`."""
    with zipfile.ZipFile(mcgen.jar_for(version, client=False)) as z:
        return sorted(n[:-6].replace("/", ".") for n in z.namelist()
                      if n.startswith(prefix) and n.endswith(".class") and any(k in z.read(n) for k in needles))


def _class_methods(version: str, classes: list[str]):
    """(short class name, method name, its instructions) of every method of these classes (javap -p -c)."""
    current = method = None
    body: list[str] = []
    out = []
    for line in mcgen.javap_text(version, ["-p", "-c"], classes).splitlines():
        m = re.match(r"^(?:public |protected |private |abstract |final |static )*(?:class|interface|enum) ([\w.$]+)", line)
        if m:
            current, method = m.group(1).rsplit(".", 1)[1], None
            continue
        m = re.match(r"^  (?:[\w.$<>\[\], ?]+ )?([\w.$<>]+)\(.*\)(?: throws .*)?;$", line)
        if m:
            method, body = m.group(1).rsplit(".", 1)[-1], []      # (a constructor is named as its class, in full)
            out.append((current, method, body))
            continue
        if method and re.match(r"^\s+\d+: ", line):
            body.append(re.sub(r"^\s+\d+: ", "", line).strip())
    return out


def _constant(instruction: str):
    m = re.match(r"(?:iconst_(\d)|bipush\s+(-?\d+)|sipush\s+(-?\d+))$", instruction)
    return int(next(g for g in m.groups() if g is not None)) if m else None


def emit(hdr: str, version: str, static_regs: dict, game: dict) -> str:
    entity_ids = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    block_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:block"]["entries"].items()}

    # ---- mobs: which classes say what
    classes = _declaring(version, "net/minecraft/world/entity/", (b"xpReward", b"getBaseExperienceReward", b"shouldDropExperience"))
    set_by: dict[str, set] = {}
    elsewhere: set[str] = set()
    methods: dict[str, set[str]] = {"getBaseExperienceReward": set(), "shouldDropExperience": set()}
    should: dict[str, list[str]] = {}
    for cls, method, body in _class_methods(version, classes):
        if method in methods:
            methods[method].add(cls)
            if method == "shouldDropExperience":
                should[cls] = body
        for i, ins in enumerate(body):
            if not re.match(r"putfield\s+#\d+\s+// Field (?:[\w/$]+\.)?xpReward:I$", ins):
                continue
            if method == cls.rsplit("$", 1)[-1]:       # (javap names a constructor after its class)
                set_by.setdefault(cls, set()).add(_constant(body[i - 1]) if i else None)
            else:
                elsewhere.add(cls)
    if {c: {v} for c, v in XP_REWARD.items()} != set_by or elsewhere != set(XP_REWARD_BY_HAND) | XP_REWARD_ALSO:
        die(f"the constructors that set Mob.xpReward set {dict(sorted(set_by.items()))}, and {sorted(elsewhere)} set it "
            "elsewhere: gen_experience.XP_REWARD / XP_REWARD_BY_HAND / XP_REWARD_ALSO say otherwise - read the classes")
    if methods["getBaseExperienceReward"] != set(REWARD_METHOD):
        die(f"the classes with a getBaseExperienceReward of their own are {sorted(methods['getBaseExperienceReward'])}: "
            "read them, then gen_experience.REWARD_METHOD")
    if methods["shouldDropExperience"] != set(SHOULD_DROP):
        die(f"the classes with a shouldDropExperience of their own are {sorted(methods['shouldDropExperience'])}: "
            "read them, then gen_experience.SHOULD_DROP")
    for cls in ("Tadpole", "Monster", "Hoglin"):
        want = ["iconst_1", "ireturn"] if SHOULD_DROP[cls] else ["iconst_0", "ireturn"]
        if should[cls] != want:
            die(f"{cls}.shouldDropExperience is no longer the constant gen_experience.SHOULD_DROP has: {should[cls]}")

    rows = {}
    for t in game["entities"]["types"]:
        name, chain = t["name"].split(":", 1)[1], t["class"]
        kind = "kNone"
        if "LivingEntity" in chain:
            kind = next(REWARD_METHOD[c] for c in chain if REWARD_METHOD.get(c) is not None)
            if not next(SHOULD_DROP[c] for c in chain if c in SHOULD_DROP):
                kind = "kNone"
        amount = 0
        if kind in ("kFixed", "kPlain"):
            amount = next(({**XP_REWARD, **XP_REWARD_BY_HAND}[c] for c in chain if c in XP_REWARD or c in XP_REWARD_BY_HAND), 0)
            if amount == 0:
                kind = "kNone"
        if not 0 <= amount <= 255:
            die(f"{name}: a reward of {amount}")
        rows[entity_ids[name]] = (kind, amount, name)
    if sorted(rows) != list(range(len(entity_ids))):
        die("gamedata/entities.json does not list every entity type")

    # ---- blocks
    import pseudo
    by_class: dict[str, list[str]] = {}
    for name, gb in game["blocks"].items():
        cls = gb["hooks"].get("spawnAfterBreak", "BlockBehaviour")
        if cls in ("Block", "BlockBehaviour"):
            continue
        if cls not in XP_BLOCKS and cls not in OTHER_SPAWN_AFTER_BREAK:
            die(f"{name}: {cls}.spawnAfterBreak - read it, then gen_experience.XP_BLOCKS or OTHER_SPAWN_AFTER_BREAK")
        by_class.setdefault(cls, []).append(name)
    full = {c.rsplit(".", 1)[1]: c for c in _declaring(version, "net/minecraft/world/level/block/", (b"spawnAfterBreak",))}
    for cls in XP_BLOCKS:
        if cls not in by_class or cls not in full:
            die(f"no block's spawnAfterBreak is {cls}'s any more: gen_experience.XP_BLOCKS")
        text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [full[cls]]), r" spawnAfterBreak\(")
        if XP_BLOCK_READS[cls] not in text:
            die(f"{cls}.spawnAfterBreak no longer reads as gen_experience.XP_BLOCK_READS has it:\n{text}")
    blocks = []
    for cls, where in XP_BLOCKS.items():
        for name in by_class[cls]:
            if where == "spawner":
                blocks.append((block_ids[name], "kSpawner", 0, 0, name))
                continue
            lo = hi = -1
            if where == "xpRange":
                r = game["blocks"][name]["fields"].get("xpRange")
                if isinstance(r, dict) and set(r) == {"value"}:                              # ConstantInt
                    lo = hi = r["value"]
                elif isinstance(r, dict) and set(r) == {"minInclusive", "maxInclusive"}:     # UniformInt
                    lo, hi = r["minInclusive"], r["maxInclusive"]
                else:
                    die(f"{name}: its xpRange is {r}, neither a ConstantInt nor a UniformInt - run: mcgen.py gamedata")
            else:
                lo, hi = where
            if not 0 <= lo <= hi <= 255:
                die(f"{name}: experience of {lo} to {hi}")
            blocks.append((block_ids[name], "kRange", lo, hi, name))
    blocks.sort()

    o = [hdr, """
#include "entities.hpp"

// Where experience comes from (tools/mcgen/gen_experience.py).
namespace proto::gen::experience {

// ---- what a mob that dies leaves: LivingEntity.getBaseExperienceReward, by entity type
//   kFixed   `amount` (Mob.xpReward), and one to three more for each thing it wears or holds
//   kPlain   `amount` and no more
//   kAnimal  1 + nextInt(3)
//   kCube    1 + nextInt(2)
"""]
    for i, k in enumerate(REWARD_KINDS):
        o.append(f"inline constexpr unsigned char {k} = {i};\n")
    o.append("struct Reward {\n    unsigned char kind, amount;\n};\n"
             "inline constexpr Reward kReward[entity_type::kCount] = {\n")
    for i in range(len(rows)):
        kind, amount, name = rows[i]
        o.append(f"    {{{kind}, {amount}}},  // {name}\n")
    o.append("};\n\n// ---- what a block that breaks gives: the classes whose spawnAfterBreak drops experience, by block id\n"
             "//   kRange    UniformInt / ConstantInt: min + nextInt(max - min + 1), through the tool's enchantments\n"
             "//   kSpawner  15 + nextInt(15) + nextInt(15), whatever the tool\n")
    for i, k in enumerate(BLOCK_KINDS):
        o.append(f"inline constexpr unsigned char {k} = {i};\n")
    o.append("struct Block {\n    unsigned short block;\n    unsigned char kind, min, max;\n};\n"
             f"inline constexpr Block kBlocks[{len(blocks)}] = {{\n")
    for block, kind, lo, hi, name in blocks:
        o.append(f"    {{{block}, {kind}, {lo}, {hi}}},  // {name.split(':', 1)[1]}\n")
    o.append("};\n\n}  // namespace proto::gen::experience\n")
    return "".join(o)
