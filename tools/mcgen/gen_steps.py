# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what is heard of an entity as it walks and swims.

Emitted file:
  steps.hpp   kRows: per entity type whether it is heard at all as it moves (Entity.getMovementEmission), how far
              one step is (nextStep), what a step sounds like and how loud (playStepSound, getStepSound) and what a
              stroke in water does (getSwimSound, playSwimSound); and the block tags a step asks about.

A table by class over the whole jar, as gen_mobs.MALUS is, and not a fact of each class of gen_mobs.PORTED_MOBS: what
moves here is more than what thinks here (a wolf nobody gave a mind to is carried by a river, an armor stand is pushed
by a piston), and a type's row is the same with a mind and without. A class that thinks here has nothing to enter: its
methods of STEP_METHODS are `"engine"` in PORTED_MOBS, and this table is what answers them.

Every entity class of the jar that declares one of STEP_METHODS is in one of the tables below - what does not live is
there by name as left out -, and what the table says is held to the body in the bytecode: a class that is new, is gone,
or reads another way stops the generator. So does one that overrides what is ported of Entity itself (ENGINE).
"""
from __future__ import annotations

import hashlib
import json
import re
import zipfile

import gen_damage
import mcgen
import pseudo
from mcgen import die, jar_for

STEP_METHODS = ("getMovementEmission", "nextStep", "playStepSound", "getStepSound", "getSwimSound", "playSwimSound", "onFlap")

# ---- Entity's own, which src/phys/physics.cpp (step_due) and server/entities/steps.cpp are the port of: the digest of
# the lines `mcgen.py pseudo` prints of each.
ENGINE = {
    "applyMovementEmissionAndPlaySound": "47fe4ea5b90e", "isStateClimbable": "d36192caba40",
    "vibrationAndSoundEffectsFromBlock": "5e2ad6dda4f2", "processFlappingMovement": "2e2d6f1b6a09", "nextStep": "bf234e95b53b",
    "getSwimSound": "488d0a827596", "walkingStepSound": "05e15adb9e42", "waterSwimSound": "476681df6144",
    "playStepSound": "a40ff5f419bf", "shouldPlayAmethystStepSound": "cfc9315e26e4", "playAmethystStepSound": "180648bca972",
    "playSwimSound": "a0b218ce6c06", "getMovementEmission": "d80cc7610667",
    # (...and these, which nothing of Entity's calls but Player.playStepSound.)
    "getPrimaryStepSoundBlockPos": "8cf91690d1b8", "playCombinationStepSounds": "b471d41bd562", "playMuffledStepSound": "f0e5f0d3869b",
}

# ---- Entity.getMovementEmission: ALL, but for these. EVENTS: game events (Row::told), and never a sound (Endermite and
# Silverfish have a playStepSound that nothing ever calls).
EMISSION = {
    "Bat": "EVENTS", "Breeze": "EVENTS", "Endermite": "EVENTS", "Guardian": "EVENTS", "Silverfish": "EVENTS", "Squid": "EVENTS",
    "Shulker": "NONE",
}
# ...and a player's, which is read as a whole: "!flying && (!onGround() || !isDiscrete()) ? ALL : NONE" is phys' to ask
# (Kind::steps, Kind::carefully), and its playStepSound - with a stroke in water, with what lies on the block - is
# Game::play_player_step.
PLAYER = {"getMovementEmission": "56f0e6bda8b0", "playStepSound": "8f602ea2bc1e"}
PLAYERS = {"Player"}
# ...and of what does not live, whose row says so of each of them: left out, by name. NONE is not heard in vanilla either;
# EVENTS is a game event and no sound.
LIFELESS = {
    "AbstractArrow": "NONE", "EndCrystal": "NONE", "ExperienceOrb": "NONE", "FallingBlockEntity": "NONE", "FishingHook": "NONE",
    "ItemEntity": "NONE", "PrimedTnt": "NONE",
    "AbstractBoat": "EVENTS", "AbstractMinecart": "EVENTS",
}
# A lifeless class that says nothing has Entity's ALL. Of those that move themselves (Entity.move) there is this one, and it is
# heard where it goes along the ground: by the block's own step. The rest - a snowball, a painting, a display - are moved so only
# by what pushes them, a piston or a shulker: left out, what is pushed takes no step for it.
LIFELESS_HEARD = {"FireworkRocketEntity"}

# ---- nextStep: "(float)((int)moveDist + 1)", but for these: "moveDist + this".
NEXT_STEP = {"Strider": 0.6, "Turtle": 0.15, "Warden": 0.55}

# ---- playStepSound: Entity's plays the block's own (its step sound at 0.15 of its volume, at its pitch). Else:
#   ("sound", field of SoundEvents, volume)                    "this.playSound(SoundEvents.X, 0.15f, 1)"
#   ("own", volume)                                            the same of getStepSound(): STEP_SOUND below has the class's
#   ("set", registry of its sound variants, volume)            the same of getSoundSet().stepSound(): a grown one's, a young one's
#   ("none",)                                                  an empty body
#   (when, field, field when it is so, volume, digest)         one of two - "young": isBaby(), "sand": the block is in
#                                                              #camel_sand_step_sound_blocks, "lava": isInLava()
#   ("horse", digest), ("copper", digest), ("cube", digest)    read below, where each is made a row
STEPS = {
    "AbstractCow": ("set", "cow_sound_variant", 0.15), "Pig": ("set", "pig_sound_variant", 0.15),
    "Chicken": ("set", "chicken_sound_variant", 0.15), "Wolf": ("set", "wolf_sound_variant", 0.15),
    "Zombie": ("own", 0.15), "AbstractSkeleton": ("own", 0.15),
    "Armadillo": ("sound", "ARMADILLO_STEP", 0.15), "Creaking": ("sound", "CREAKING_STEP", 0.15),
    "Endermite": ("sound", "ENDERMITE_STEP", 0.15), "Frog": ("sound", "FROG_STEP", 0.15), "Goat": ("sound", "GOAT_STEP", 0.15),
    "Hoglin": ("sound", "HOGLIN_STEP", 0.15), "Llama": ("sound", "LLAMA_STEP", 0.15), "Panda": ("sound", "PANDA_STEP", 0.15),
    "Parrot": ("sound", "PARROT_STEP", 0.15), "Piglin": ("sound", "PIGLIN_STEP", 0.15),
    "PiglinBrute": ("sound", "PIGLIN_BRUTE_STEP", 0.15), "PolarBear": ("sound", "POLAR_BEAR_STEP", 0.15),
    "Ravager": ("sound", "RAVAGER_STEP", 0.15), "Sheep": ("sound", "SHEEP_STEP", 0.15),
    "Silverfish": ("sound", "SILVERFISH_STEP", 0.15), "Sniffer": ("sound", "SNIFFER_STEP", 0.15),
    "Spider": ("sound", "SPIDER_STEP", 0.15), "Zoglin": ("sound", "ZOGLIN_STEP", 0.15),
    "IronGolem": ("sound", "IRON_GOLEM_STEP", 1.0), "Warden": ("sound", "WARDEN_STEP", 10.0),
    "AbstractFish": ("none",), "AbstractNautilus": ("none",), "Allay": ("none",), "Bee": ("none",), "HappyGhast": ("none",),
    "Turtle": ("young", "TURTLE_SHAMBLE", "TURTLE_SHAMBLE_BABY", 0.15, "5f05f12042e9"),
    "Camel": ("sand", "CAMEL_STEP", "CAMEL_STEP_SAND", 1.0, "0649c103ce42"),
    "CamelHusk": ("sand", "CAMEL_HUSK_STEP", "CAMEL_HUSK_STEP_SAND", 0.4, "39c55413e7aa"),
    "Strider": ("lava", "STRIDER_STEP", "STRIDER_STEP_LAVA", 1.0, "aab3e4477ed3"),
    "AbstractHorse": ("horse", "c7a7c194e92f"),
    "CopperGolem": ("copper", "3c72408c95ac"),
    "SulfurCube": ("cube", "a3335115bda2"),
}
WHENS = {"young": "kYoung", "sand": "kOnSand", "lava": "kInLava"}
STEP_SOUND = {
    "Zombie": "ZOMBIE_STEP", "Husk": "HUSK_STEP", "Drowned": "DROWNED_STEP", "ZombieVillager": "ZOMBIE_VILLAGER_STEP",
    "Skeleton": "SKELETON_STEP", "Stray": "STRAY_STEP", "Bogged": "BOGGED_STEP", "Parched": "PARCHED_STEP",
    "WitherSkeleton": "WITHER_SKELETON_STEP",
}
# AbstractHorse.isWoodSoundType: these of SoundType's. Told by the sound a block is placed with, which no other type has (its
# step would not do: HARD_CROP has WOOD's, and a melon's stem is stood on - under a carpet).
HORSE_WOOD = ("WOOD", "NETHER_WOOD", "STEM", "CHERRY_WOOD", "BAMBOO_WOOD")

# ---- getSwimSound: entity.generic.swim, but for these. (field, a young one's)
SWIMS = {
    "Monster": ("HOSTILE_SWIM", None), "Hoglin": ("HOSTILE_SWIM", None), "Drowned": ("DROWNED_SWIM", None),
    "AbstractFish": ("FISH_SWIM", None), "Axolotl": ("AXOLOTL_SWIM", None), "Dolphin": ("DOLPHIN_SWIM", None),
    "Turtle": ("TURTLE_SWIM", None), "ZombieNautilus": ("ZOMBIE_NAUTILUS_SWIM", None), "Player": ("PLAYER_SWIM", None),
    "Nautilus": ("NAUTILUS_SWIM", "BABY_NAUTILUS_SWIM"),
    # (Off the ground: on it, it steps in the water - and what is on the ground takes a step and never a stroke.)
    "SkeletonHorse": ("SKELETON_HORSE_SWIM", None),
}
SWIM_BY_HAND = {"SkeletonHorse": "7399cb3d18a0"}
# ---- playSwimSound(volume): as loud as it is given (one at the most), but for these: (times this, this at the most, digest)
SWIM_VOLUME = {"Turtle": (1.5, None, "5bef3d417a6b"), "SkeletonHorse": (25.0, 0.1, "222922cff976")}

# ---- isFlapping, onFlap: a game event (phys::fly) - and a parrot's is heard (entity.parrot.fly: Game::tell_move), and a dragon's,
# which a client makes for itself. (What else flaps - a bat, a bee, a phantom, a vex by the count of its ticks, an allay whenever it
# is off the ground: a game event - is gen_physics.FLIES'.)
FLAPS = {"Chicken": "bfa38b211296", "Parrot": "06e2bb37fff4", "EnderDragon": "ef78772fccad"}
# ---- checkFallDamage: Entity's tells of who came down (HIT_GROUND), but these classes' is empty (Row::lands is false).
NEVER_LAND = {"Allay", "Bat", "Bee", "Ghast", "HappyGhast", "Parrot", "Phantom"}


def _bodies(version: str, cls: str) -> dict[str, list[str]]:
    """{method: its whole body} as `pseudo` prints it, labels too."""
    out: dict[str, list[str]] = {}
    name = None
    for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [cls]), None, fields=False).splitlines():
        m = re.match(r"^  (?! )(?:[\w.$<>\[\]?, ]+ )?([\w$<>]+)\(.*\)(?: \{|;)$", line)
        if m:
            out.setdefault(m.group(1), [])
            name = m.group(1) if line.endswith("{") else None      # (abstract, or with nothing in it)
        elif line == "  }":
            name = None
        elif name:
            out[name].append(line.strip())
    return out


def _digest(lines: list[str]) -> str:
    return hashlib.sha256("\n".join(lines).encode()).hexdigest()[:12]


def _ident(name: str) -> str:
    return "k" + "".join(p[:1].upper() + p[1:] for p in re.split(r"[_.]", name) if p)


def _java(volume: float) -> str:
    return "1" if volume == 1 else f"{volume!r}f"       # (pseudo prints fconst_1 as an int)


def emit(hdr: str, version: str, game: dict, sounds: dict[str, int], block_tags: dict[str, list[int]], cfloat32, data) -> str:
    """`sounds`: sound_event ids by name; `block_tags`: flattened to block ids."""
    problems: list[str] = []
    fields = gen_damage.sound_fields(version)

    def sound(field: str) -> int:
        name = fields.get(field)
        if name is None or f"minecraft:{name}" not in sounds:
            die(f"gen_steps: SoundEvents.{field} is no sound of the registry")
        return sounds[f"minecraft:{name}"]

    def held(cls: str, method: str, lines: list[str], digest: str | None) -> None:
        if _digest(lines) != digest:
            problems.append(f"{cls}.{method} is {_digest(lines)}, entered as {digest}")

    # ---- every class that says anything of it
    asked = {*STEP_METHODS, *ENGINE}
    named, movers = [], []
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        for n in sorted(z.namelist()):
            if n.startswith("net/minecraft/world/entity/") and n.endswith(".class"):
                code, fq = z.read(n), n[:-6].replace("/", ".")
                named += [fq] if any(m.encode() in code for m in asked) else []
                movers += [fq] if b"MoverType" in code and b"SELF" in code else []
    declared: dict[str, dict[str, list[str]]] = {}
    for fq in named:
        said = {m: body for m, body in _bodies(version, fq).items() if m in asked}
        if said:
            declared[fq.rsplit(".", 1)[1]] = said
    entity = declared.pop("Entity")
    for method, digest in ENGINE.items():
        held("Entity", method, entity.get(method, []), digest)

    living = {c for t in game["entities"]["types"] if "LivingEntity" in t["class"] for c in t["class"]} - {"Entity"}
    lifeless = {c for t in game["entities"]["types"] if "LivingEntity" not in t["class"] for c in t["class"]} - {"Entity"}
    entered = {"getMovementEmission": set(EMISSION) | PLAYERS | set(LIFELESS), "nextStep": set(NEXT_STEP),
               "playStepSound": set(STEPS) | PLAYERS, "getStepSound": set(STEP_SOUND) | {"AbstractSkeleton"},
               "getSwimSound": set(SWIMS), "playSwimSound": set(SWIM_VOLUME), "onFlap": set(FLAPS)}
    for method in sorted(asked):    # (what is ported of Entity itself - a stroke, a flap, which block is asked - nobody has of its own)
        has, classes = {c for c, said in declared.items() if method in said}, entered.get(method, set())
        if has != classes:
            problems.append(f"{method}: declared by {sorted(has - classes)} and not entered, entered of {sorted(classes - has)} and not declared")
    if strangers := set(declared) - living - lifeless:
        problems.append(f"{sorted(strangers)} say something of it and are of no entity type")
    if wrong := set(LIFELESS) - lifeless:
        problems.append(f"{sorted(wrong)} are entered as lifeless and are not")
    moves = {fq.rsplit(".", 1)[1] for fq in movers if fq.rsplit(".", 1)[1] in lifeless and
             "this.move(MoverType.SELF," in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [fq]), None, fields=False)}
    if moves - set(LIFELESS) != LIFELESS_HEARD:
        problems.append(f"{sorted(moves - set(LIFELESS))} do not live, move themselves and say nothing of being heard: gen_steps.LIFELESS_HEARD")
    empty = set()
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        for fq in (n[:-6].replace("/", ".") for n in sorted(z.namelist())
                   if n.startswith("net/minecraft/world/entity/") and n.endswith(".class") and b"checkFallDamage" in z.read(n)):
            if "  protected void checkFallDamage(double, boolean, BlockState, BlockPos);" in \
                    pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [fq]), None, fields=False).splitlines():
                empty.add(fq.rsplit(".", 1)[1])
    if empty != NEVER_LAND:
        problems.append(f"{sorted(empty)} have an empty checkFallDamage, entered are {sorted(NEVER_LAND)}")
    if problems:
        die("gen_steps: what is heard of an entity that moves is not what was read (mcgen.py pseudo; then its tables):\n       " +
            "\n       ".join(problems))

    def reads(cls: str, method: str, *lines: str) -> None:
        if declared[cls][method] != list(lines):
            problems.append(f"{cls}.{method} reads {declared[cls][method]}, not {list(lines)}")

    for cls, emission in (EMISSION | LIFELESS).items():
        reads(cls, "getMovementEmission", f"return Entity$MovementEmission.{emission};")
    for cls, more in NEXT_STEP.items():
        reads(cls, "nextStep", f"return this.moveDist + {_java(more)};")
    for cls, step in STEPS.items():
        if step[0] == "sound":
            reads(cls, "playStepSound", f"this.playSound(SoundEvents.{step[1]}, {_java(step[2])}, 1);")
        elif step[0] == "own":
            reads(cls, "playStepSound", f"this.playSound(this.getStepSound(), {_java(step[1])}, 1);")
        elif step[0] == "set":
            reads(cls, "playStepSound", f"this.playSound(this.getSoundSet().stepSound().value(), {_java(step[2])}, 1);")
        elif step[0] == "none":
            reads(cls, "playStepSound")
        else:
            held(cls, "playStepSound", declared[cls]["playStepSound"], step[-1])
    for cls, field in STEP_SOUND.items():
        reads(cls, "getStepSound", f"return SoundEvents.{field};")
    for cls, (field, young) in SWIMS.items():
        if cls in SWIM_BY_HAND:
            held(cls, "getSwimSound", declared[cls]["getSwimSound"], SWIM_BY_HAND[cls])
        elif young:
            if declared[cls]["getSwimSound"][-1] != f"return {{SoundEvents.{young} | SoundEvents.{field}}};" or \
                    declared[cls]["getSwimSound"][0] != "if (!this.isBaby()) goto L13;":
                problems.append(f"{cls}.getSwimSound reads {declared[cls]['getSwimSound']}")
        else:
            reads(cls, "getSwimSound", f"return SoundEvents.{field};")
    for cls, (_, _, digest) in SWIM_VOLUME.items():
        held(cls, "playSwimSound", declared[cls]["playSwimSound"], digest)
    for cls, digest in FLAPS.items():
        held(cls, "onFlap", declared[cls]["onFlap"], digest)
    for method, digest in PLAYER.items():
        held("Player", method, declared["Player"][method], digest)

    # ---- the sounds a horse makes on wood
    placed = {}     # SoundType: (volume, pitch, broken, walked on, placed, hit, landed on)
    for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, ["net.minecraft.world.level.block.SoundType"]), None,
                              fields=False).splitlines():
        m = re.fullmatch(r"\s+(\w+) = new SoundType\([^,]+, [^,]+, SoundEvents\.\w+, SoundEvents\.\w+, SoundEvents\.(\w+), .*\);", line)
        if m:
            placed[m.group(1)] = m.group(2)
    if not set(HORSE_WOOD) <= set(placed):
        die("gen_steps: SoundType is not made the way it is read here")
    wood = [placed[name] for name in HORSE_WOOD]
    if {name for name, place in placed.items() if place in wood} != set(HORSE_WOOD):
        problems.append("a SoundType is placed with the sound of one of AbstractHorse.isWoodSoundType's: it is not told from it (gen_steps.HORSE_WOOD)")
    horse = _bodies(version, "net.minecraft.world.entity.animal.equine.AbstractHorse")["isWoodSoundType"]
    if set(re.findall(r"SoundType\.(\w+)", " ".join(horse))) != set(HORSE_WOOD):
        problems.append(f"AbstractHorse.isWoodSoundType reads {horse}")
    # ---- a copper golem's, by how far it has weathered (CopperGolem.playStepSound: getOxidationLevel(getWeatherState()).stepSound())
    levels = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, ["net.minecraft.world.entity.animal.golem.CopperGolemOxidationLevels"]),
                           None, fields=True)
    green = []
    for state in ("UNAFFECTED", "EXPOSED", "WEATHERED", "OXIDIZED"):
        m = re.search(rf"^    {state} = new CopperGolemOxidationLevel\((?:SoundEvents\.\w+, ){{3}}SoundEvents\.(\w+_STEP), ", levels, re.M)
        if not m:
            die(f"gen_steps: CopperGolemOxidationLevels.{state} is not made the way it is read here")
        green.append(sound(m.group(1)))
    # (Game::play_step says how loud a block's step can be, before it looks which block: as loud as the row says, at the most.)
    if max(b["sound"]["volume"] for b in game["blocks"].values()) > 1:
        problems.append("a block's SoundType is louder than 1")
    if problems:
        die("gen_steps: what is heard of an entity that moves is not what was read (mcgen.py pseudo; then its tables):\n       " +
            "\n       ".join(problems))

    # ---- a sound set's step sounds: the classic variant's (what a type with no mind to have drawn one has: Game::sound_set
    # has the entity's own)
    def of_set(registry: str) -> tuple[int, int]:
        whole = json.loads(data.zip.read(f"data/minecraft/{registry}/classic.json"))
        grown, young = whole.get("adult_sounds", whole), whole.get("baby_sounds", whole)
        return sounds[grown["step_sound"]], sounds[young["step_sound"]]

    def every(registry: str) -> set[int]:
        return {sounds[m] for n in data.names if n.startswith(f"data/minecraft/{registry}/")
                for m in re.findall(r'"step_sound": "([^"]+)"', data.zip.read(n).decode())}

    def nearest(chain: list[str], table) -> str | None:
        return next((c for c in chain if c in table), None)

    rows = []
    for t in sorted(game["entities"]["types"], key=lambda t: t["id"]):
        chain, name = t["class"], t["name"].split(":", 1)[1]
        by = {"heard": False, "told": False, "lands": nearest(chain, NEVER_LAND) is None, "how": "kBlock", "when": "kAlways", "set": False, "next": 0.0, "sound": 0, "other": 0, "volume": 0.0,
              "swim": sound("GENERIC_SWIM"), "swim_young": 0, "scale": 1.0, "most": 2.0}
        heard = ("LivingEntity" in chain and nearest(chain, EMISSION) is None) or chain[0] in LIFELESS_HEARD
        by["told"] = heard or "EVENTS" in (EMISSION.get(nearest(chain, EMISSION)), LIFELESS.get(nearest(chain, LIFELESS)))
        if heard:
            by["heard"] = True
            if c := nearest(chain, NEXT_STEP):
                by["next"] = NEXT_STEP[c]
            if c := nearest(chain, STEPS):
                step = STEPS[c]
                if step[0] == "sound":
                    by.update(how="kSound", sound=sound(step[1]), volume=step[2])
                elif step[0] == "own":
                    own = nearest(chain, STEP_SOUND)
                    if own is None:
                        die(f"gen_steps: {name} has no getStepSound")
                    by.update(how="kSound", sound=sound(STEP_SOUND[own]), volume=step[1])
                elif step[0] == "set":
                    grown, young = of_set(step[1])
                    by.update(how="kSound", sound=grown, other=young, when="kYoung", set=True, volume=step[2])
                elif step[0] == "none":
                    by.update(how="kSilent")
                elif step[0] in WHENS:
                    by.update(how="kSound", when=WHENS[step[0]], sound=sound(step[1]), other=sound(step[2]), volume=step[3])
                elif step[0] == "horse":
                    # (With somebody on it, it gallops: that is no row, but a count of its steps - AbstractHorse.playStepSound.)
                    by.update(how="kHorse", when="kYoung", sound=sound("HORSE_STEP"), other=sound("HORSE_STEP_BABY"), volume=0.15)
                elif step[0] == "copper":
                    # (By how far it has weathered: kCopperGolem below.)
                    by.update(how="kSound", when="kGreen", sound=sound("COPPER_GOLEM_STEP"), volume=1.0)
                elif step[0] == "cube":
                    by.update(how="kCube", volume=0.15)
            if by["how"] == "kBlock":
                by["volume"] = 0.15
            if nearest(chain, PLAYERS):
                by["how"] = "kPlayer"
            if c := nearest(chain, SWIMS):
                by["swim"] = sound(SWIMS[c][0])
                by["swim_young"] = sound(SWIMS[c][1]) if SWIMS[c][1] else 0
            if c := nearest(chain, SWIM_VOLUME):
                by["scale"], most, _ = SWIM_VOLUME[c]
                by["most"] = most if most is not None else by["most"]
        rows.append((by, name))

    def tag(name: str) -> str:
        ids = sorted(block_tags[f"minecraft:{name}"])
        return f"[{len(ids)}] = {{{', '.join(map(str, ids))}}};"

    o = [hdr, """
#include "entities.hpp"

// What is heard of an entity as it walks and swims (tools/mcgen/gen_steps.py).
namespace proto::gen::steps {

// Entity.playStepSound: what a step sounds like.
enum : unsigned char {
    kBlock,   // the block's own step sound, at `volume` of its volume and at its pitch
    kSound,   // `sound` at `volume` - or `other`, by `when`
    kHorse,   // AbstractHorse's: by what the block sounds like, and what lies on it
    kCube,    // SulfurCube's: the block's own, but nothing of one that has a block in it ("if (!hasBodyItem()) super...")
    kSilent,  // nothing
    kPlayer,  // Player's: the block's own, or what lies on it, and in water a stroke besides (Game::play_player_step)
};
// ...and when it is the other of two.
enum : unsigned char {
    kAlways,
    kYoung,   // isBaby()
    kOnSand,  // the block is one of kCamelSand
    kInLava,  // isInLava()
    kGreen,   // of kCopperGolem the one of how far it has weathered (CopperGolem.playStepSound)
};

struct Row {
    float next;                // nextStep(): moveDist + this; 0: the next whole number
    float volume;
    float swim_scale;          // playSwimSound: the volume it is given times this,
    float swim_most;           // ...and no louder than this
    unsigned short sound, other;
    unsigned short swim;       // getSwimSound
    unsigned short swim_young; // ...of a young one, 0: the same
    unsigned char how, when;
    bool heard;                // getMovementEmission().emitsSounds()
    bool told;                 // ...emitsEvents(): its steps and strokes are game events
    bool lands;                // checkFallDamage is Entity's: that it came down is one
    bool set;                  // the sound is of its sound set, where it has one of its own (Game::sound_set)
};
inline constexpr Row kRows[entity_type::kCount] = {
"""]
    for by, name in rows:
        o.append(f"    {{{cfloat32(by['next'])}, {cfloat32(by['volume'])}, {cfloat32(by['scale'])}, {cfloat32(by['most'])}, {by['sound']}, "
                 f"{by['other']}, {by['swim']}, {by['swim_young']}, {by['how']}, {by['when']}, {'true' if by['heard'] else 'false'}, "
                 f"{'true' if by['told'] else 'false'}, {'true' if by['lands'] else 'false'}, {'true' if by['set'] else 'false'}}},  // {name}\n")
    o.append("};\n\n"
             "// #camel_sand_step_sound_blocks, by block id\n"
             f"inline constexpr unsigned short kCamelSand{tag('camel_sand_step_sound_blocks')}\n"
             "// #crystal_sound_blocks: a step on one rings as well (Entity.playAmethystStepSound)\n"
             f"inline constexpr unsigned short kCrystal{tag('crystal_sound_blocks')}\n"
             "// #inside_step_sound_blocks, #combination_step_sound_blocks: what a player's step sounds like, where one lies on the\n"
             "// block it is on - in its place, or with the block muffled under it (Entity.getPrimaryStepSoundBlockPos)\n"
             f"inline constexpr unsigned short kInsideStep{tag('inside_step_sound_blocks')}\n"
             f"inline constexpr unsigned short kCombinationStep{tag('combination_step_sound_blocks')}\n"
             "// AbstractHorse.isWoodSoundType, by the sound the block is placed with\n"
             f"inline constexpr unsigned short kHorseWood[{len(HORSE_WOOD)}] = {{{', '.join(str(sound(w)) for w in wood)}}};\n"
             f"inline constexpr unsigned short kHorseStepWood = {sound('HORSE_STEP_WOOD')};\n"
             "// CopperGolemOxidationLevels, stepSound: by WeatheringCopper.WeatherState\n"
             f"inline constexpr unsigned short kCopperGolem[4] = {{{', '.join(str(i) for i in green)}}};\n\n"
             "// Every sound a step or a stroke makes, by name: the rows' and the blocks' (the tests tell them by it).\n"
             "namespace sound {\n")
    names = {i: n.split(":", 1)[1] for n, i in sounds.items()}
    made = {by[key] for by, _ in rows if by["heard"] for key in ("sound", "other", "swim", "swim_young")} | {sound("HORSE_STEP_WOOD")} | set(green)
    made |= {sounds[b["sound"]["step"]] for b in game["blocks"].values()}
    made |= {step for registry in ("cow", "pig", "chicken", "wolf") for step in every(f"{registry}_sound_variant")}
    for i in sorted(made - {0}):
        o.append(f"inline constexpr unsigned {_ident(names[i])} = {i};\n")
    o.append("}  // namespace sound\n}  // namespace proto::gen::steps\n")
    return "".join(o)
