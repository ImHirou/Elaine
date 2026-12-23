# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what being hurt reads - the damage types, and what an entity type says of pain.

Emitted file:
  damage.hpp   kTypes: minecraft:damage_type in the order clients are sent the registry (the id a
               damage_event names) - message id, exhaustion, how it scales, what a player sounds like,
               which kind of death message, and its tags as bits (every tag of the registry: one bit
               each, kTag*); kEffectSound: DamageEffects.sound(); kEntity: per entity type the sounds
               of its pain, its death and its fall, how loud it is, how much air it holds, and the
               entity type tags the hurt path asks about.

A sound is what the method of the entity's class returns. Where that is one constant the generator
reads it from the bytecode; where the method computes - by a variant, by whether the entity is in
water, by a state this server has no word for - the answer is written down in SOUND_BY_HAND, read
from the class, for the entity as this server has it. A class that declares one of the methods and
is in neither place stops the generator.
"""
from __future__ import annotations

import hashlib
import json
import re

import mcgen
import pseudo
from mcgen import die

SOUND_EVENTS = "net.minecraft.sounds.SoundEvents"
SOUND_METHODS = ("getHurtSound", "getDeathSound", "getFallSounds", "getSoundVolume", "getVoicePitch", "getMaxAirSupply",
                 "canBreatheUnderwater", "canFreeze", "isSensitiveToWater", "decreaseAirSupply")

# (method, class) -> what it answers here. A string: a field of SoundEvents. ("water", wet, dry): wet while
# Entity.isInWater(); ("eyes", wet, dry): while isUnderWater(). ("variant", registry path, key): the sound a
# data-driven sound variant names - the `classic` one, an adult's: nothing here draws a variant.
SOUND_BY_HAND = {
    ("getHurtSound", "AbstractCow"): ("variant", "cow_sound_variant", "hurt_sound"),
    ("getDeathSound", "AbstractCow"): ("variant", "cow_sound_variant", "death_sound"),
    ("getHurtSound", "Pig"): ("variant", "pig_sound_variant", "hurt_sound"),
    ("getDeathSound", "Pig"): ("variant", "pig_sound_variant", "death_sound"),
    ("getHurtSound", "Chicken"): ("variant", "chicken_sound_variant", "hurt_sound"),
    ("getDeathSound", "Chicken"): ("variant", "chicken_sound_variant", "death_sound"),
    ("getHurtSound", "Cat"): ("variant", "cat_sound_variant", "hurt_sound"),
    ("getDeathSound", "Cat"): ("variant", "cat_sound_variant", "death_sound"),
    ("getHurtSound", "Wolf"): ("variant", "wolf_sound_variant", "hurt_sound"),      # (no armor that would take the hit)
    ("getDeathSound", "Wolf"): ("variant", "wolf_sound_variant", "death_sound"),
    ("getHurtSound", "Armadillo"): "ARMADILLO_HURT",                # not scared: that is a brain's
    ("getHurtSound", "CopperGolem"): "COPPER_GOLEM_HURT",           # WeatherState.UNAFFECTED: nothing weathers a golem here
    ("getDeathSound", "CopperGolem"): "COPPER_GOLEM_DEATH",
    ("getHurtSound", "Creaking"): None,                             # not bound to a heart: Monster's
    ("getHurtSound", "Drowned"): ("water", "DROWNED_HURT_WATER", "DROWNED_HURT"),
    ("getDeathSound", "Drowned"): ("water", "DROWNED_DEATH_WATER", "DROWNED_DEATH"),
    ("getHurtSound", "Guardian"): ("water", "GUARDIAN_HURT", "GUARDIAN_HURT_LAND"),
    ("getDeathSound", "Guardian"): ("water", "GUARDIAN_DEATH", "GUARDIAN_DEATH_LAND"),
    ("getHurtSound", "ElderGuardian"): ("water", "ELDER_GUARDIAN_HURT", "ELDER_GUARDIAN_HURT_LAND"),
    ("getDeathSound", "ElderGuardian"): ("water", "ELDER_GUARDIAN_DEATH", "ELDER_GUARDIAN_DEATH_LAND"),
    ("getHurtSound", "Goat"): "GOAT_HURT",                          # not a screaming one: that is drawn as it spawns
    ("getDeathSound", "Goat"): "GOAT_DEATH",
    ("getHurtSound", "HappyGhast"): "HAPPY_GHAST_HURT",             # a grown one's: of a young one its class says (ClassHooks)
    ("getDeathSound", "HappyGhast"): "HAPPY_GHAST_DEATH",
    ("getHurtSound", "Horse"): "HORSE_HURT",
    ("getDeathSound", "Horse"): "HORSE_DEATH",
    ("getHurtSound", "Turtle"): "TURTLE_HURT",
    ("getDeathSound", "Turtle"): "TURTLE_DEATH",
    ("getHurtSound", "Nautilus"): ("eyes", "NAUTILUS_HURT", "NAUTILUS_HURT_ON_LAND"),
    ("getDeathSound", "Nautilus"): ("eyes", "NAUTILUS_DEATH", "NAUTILUS_DEATH_ON_LAND"),
    ("getHurtSound", "ZombieNautilus"): ("eyes", "ZOMBIE_NAUTILUS_HURT", "ZOMBIE_NAUTILUS_HURT_ON_LAND"),
    ("getDeathSound", "ZombieNautilus"): ("eyes", "ZOMBIE_NAUTILUS_DEATH", "ZOMBIE_NAUTILUS_DEATH_ON_LAND"),
    # A cube of size 1, which is what one is made as here (its size is entity data nothing sets): isTiny().
    ("getHurtSound", "MagmaCube"): "MAGMA_CUBE_HURT_SMALL",
    ("getDeathSound", "MagmaCube"): "MAGMA_CUBE_DEATH_SMALL",
    ("getHurtSound", "Slime"): "SLIME_HURT_SMALL",
    ("getDeathSound", "Slime"): "SLIME_DEATH_SMALL",
    ("getHurtSound", "SulfurCube"): "SULFUR_CUBE_SMALL_HURT",
    ("getDeathSound", "SulfurCube"): "SULFUR_CUBE_SMALL_DEATH",
    ("getHurtSound", "Shulker"): "SHULKER_HURT_CLOSED",             # closed: its peek is 0 until a brain opens it
    ("getHurtSound", "Player"): "PLAYER_HURT",                      # (by the damage type's effects: kEffectSound)
    ("getHurtSound", "AbstractCubeMob"): None,                      # abstract
    ("getDeathSound", "AbstractCubeMob"): None,
}
# getSoundVolume where it is no constant: 0.4 times the size of a cube (1), a grown happy ghast's (a young one's: ClassHooks::volume).
VOLUME_BY_HAND = {"AbstractCubeMob": 0.4, "HappyGhast": 4.0}
# getVoicePitch: LivingEntity's is (nextFloat - nextFloat) * 0.2 + 1 (a baby's + 1.5: none here). The classes
# with another: a player's and a happy ghast's is 1, a bat's 0.95 of LivingEntity's, a parrot's the same draw by
# another name (Parrot.getPitch), and the zombie villager's is
# LivingEntity's with other numbers for a baby.
PITCH = {"Player": "kPitchOne", "HappyGhast": "kPitchOne", "Bat": "kPitchBat", "Parrot": "kPitchVoice", "ZombieVillager": "kPitchVoice",
         "LivingEntity": "kPitchVoice"}
PITCHES = ["kPitchVoice", "kPitchOne", "kPitchBat"]
# canBreatheUnderwater / canFreeze beside the tag: a happy ghast is Animal's once it is grown (YOUNG_BREATHE); a sulfur cube
# without a block in it is AbstractCubeMob's; a skeleton never freezes (it becomes a stray: no conversion here either).
BREATHES_AS_TAG = {"SulfurCube", "LivingEntity"}
# ...and those whose young breathe water whatever the tag says - "if (isBaby()) return true; return super.canBreatheUnderwater()".
YOUNG_BREATHE = {"HappyGhast"}
NEVER_FREEZES = {"Skeleton"}
FREEZES_AS_TAG = {"SulfurCube", "LivingEntity", "Entity"}
ENTITY_FLAGS = [
    ("kFallImmune", "#fall_damage_immune"),
    ("kBreathesWater", "LivingEntity.canBreatheUnderwater(): #can_breathe_under_water"),
    ("kFreezeImmune", "Entity.canFreeze() is false: #freeze_immune_entity_types, a skeleton"),
    ("kFreezeHurtsExtra", "#freeze_hurts_extra_types: five times the damage"),
    ("kWaterSensitive", "LivingEntity.isSensitiveToWater(): water hurts it"),
    ("kWetByEyes", "its sounds are the wet ones while isUnderWater(), not isInWater()"),
    ("kUndead", "#undead"),
    ("kKeepsAir", "its decreaseAirSupply gives back what it is given: under water it never loses its breath (IronGolem)"),
]

# What breathes in water and not out of it (`handleAirSupply`, behind LivingEntity.baseTick: Game::gasp): the class that declares
# it - or increaseAirSupply -, what it is here, and the digest of its body as `pseudo` prints it. A type is by the nearest.
GILLS = {
    "WaterAnimal": ("kGillsWater", "eff06dc02278"),
    "AgeableWaterCreature": ("kGillsWater", "8b8f5f672a22"),
    "Axolotl": ("kGillsRain", "47b0d606c7a2"),
    "Nautilus": ("kGillsNautilus", "e425f8e0cdf8"),
    "Dolphin": ("kLungsAtOnce", "319fde187d19"),
}
GILL_KINDS = [
    ("kGillsNone", "LivingEntity's breath: four points a tick come back"),
    ("kGillsWater", "a fish, a squid: out of water it loses a point a tick, and twenty ticks after the last is hurt by two (drown)"),
    ("kGillsRain", "an axolotl: out of water and of the rain, and what hurts it is that it is dry (dry_out) - not of one with NoAI"),
    ("kGillsNautilus", "a nautilus: out of water, dry_out - not of one with NoAI"),
    ("kLungsAtOnce", "a dolphin: it holds its breath under water as a cow does, and has all of it back at once"),
]


def _air_digest(version: str, full: str) -> str:
    text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [full]), None, fields=False)
    bodies = re.findall(r"^  protected (?:void handleAirSupply|int increaseAirSupply)\((?:[^\n]*;$|[^\n]*\{\n.*?^  \}$)", text, re.M | re.S)
    return hashlib.sha256("\n".join(bodies).encode()).hexdigest()[:12]


def _ident(name: str) -> str:
    return "k" + "".join(p[:1].upper() + p[1:] for p in re.split(r"[_.:/]", name) if p)


def _float(x: float) -> str:
    r = repr(float(x))
    return (r if ("." in r or "e" in r) else r + ".0") + "f"


def sound_fields(version: str) -> dict[str, str]:
    """SoundEvents: field -> the sound's name, read off the static initializer (ldc name, register, putstatic)."""
    out, pending = {}, None
    for line in mcgen.javap_text(version, ["-p", "-c"], [SOUND_EVENTS]).splitlines():
        m = re.search(r"ldc(?:_w)?\s+#\d+\s+// String (\S+)", line)
        if m:
            pending = m.group(1)
            continue
        m = re.search(r"putstatic\s+#\d+\s+// Field (\w+):", line)
        if m and pending:
            out[m.group(1)] = pending
            pending = None
    if out.get("GENERIC_HURT") != "entity.generic.hurt" or out.get("PLAYER_HURT_DROWN") != "entity.player.hurt_drown":
        die("SoundEvents is not registered the way gen_damage reads it")
    return out


def methods_of(version: str, classes: list[str]) -> dict[tuple[str, str], list[str]]:
    """{(short class, method): its instructions} for SOUND_METHODS, of these classes (javap -p -c)."""
    out: dict[tuple[str, str], list[str]] = {}
    current = method = None
    for line in mcgen.javap_text(version, ["-p", "-c"], sorted(classes)).splitlines():
        m = re.match(r"^(?:public |protected |private |abstract |final |static )*(?:class|interface|enum) ([\w.$]+)", line)
        if m:
            current, method = m.group(1).rsplit(".", 1)[1], None
            continue
        m = re.match(r"^  (?:[\w.$<>\[\], ]+ )?(\w+)\(.*\)(?: throws .*)?;$", line)
        if m:
            method = m.group(1) if m.group(1) in SOUND_METHODS else None
            if method:
                out.setdefault((current, method), [])
            continue
        if method and re.match(r"^\s+\d+: ", line):
            out[(current, method)].append(re.sub(r"^\s+\d+: ", "", line).strip())
    return out


def _field(instruction: str) -> str | None:
    m = re.search(r"getstatic\s+#\d+\s+// Field (?:net/minecraft/sounds/SoundEvents\.)?(\w+):Lnet/minecraft/sounds/SoundEvent;", instruction)
    return m.group(1) if m else None


def emit(hdr: str, version: str, data, static_regs: dict, game: dict, flatten_tags) -> str:
    sounds = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:sound_event"]["entries"].items()}
    fields = sound_fields(version)

    def sound(field: str) -> int:
        if field not in fields or fields[field] not in sounds:
            die(f"gen_damage: SoundEvents.{field} is no sound of the registry")
        return sounds[fields[field]]

    # ---- damage types
    names = data.entries("damage_type")
    ids = {n: i for i, n in enumerate(names)}
    tags = flatten_tags(data.tags("damage_type"), ids, "minecraft:damage_type")
    tag_names = sorted(tags)
    if len(tag_names) > 64:
        die(f"{len(tag_names)} damage type tags: kTypes has 64 bits for them")
    effects = []       # DamageEffects, by ordinal: (serialized name, sound)
    pending = None
    for line in mcgen.javap_text(version, ["-p", "-c"], ["net.minecraft.world.damagesource.DamageEffects"]).splitlines():
        m = re.search(r"ldc(?:_w)?\s+#\d+\s+// String (\S+)", line)
        if m:
            pending = m.group(1)
        f = re.search(r"getstatic\s+#\d+\s+// Field net/minecraft/sounds/SoundEvents\.(\w+):", line)
        if f and pending:
            effects.append((pending, f.group(1)))
            pending = None
    if [e[0] for e in effects] != ["hurt", "thorns", "drowning", "burning", "poking", "freezing"]:
        die(f"DamageEffects are {effects}: read the class, then gen_damage")
    scalings = ["never", "when_caused_by_living_non_player", "always"]                # DamageScaling, by ordinal
    messages = ["default", "fall_variants", "intentional_game_design"]                 # DeathMessageType
    o = [hdr, """
#include <string_view>

#include "entities.hpp"

// Damage types and what an entity type says of being hurt (tools/mcgen/gen_damage.py).
namespace proto::gen::damage {

// ---- minecraft:damage_type, in the order of the registry clients are sent (reg::damage_type)
"""]
    for i, n in enumerate(names):
        o.append(f"inline constexpr unsigned {_ident(n.split(':', 1)[1])} = {i};\n")
    o.append(f"inline constexpr unsigned kCount = {len(names)};\n\n// Its tags (DamageTypeTags), a bit each\n")
    for i, t in enumerate(tag_names):
        o.append(f"inline constexpr unsigned long long kTag{_ident(t.split(':', 1)[1])[1:]} = 1ull << {i};\n")
    o.append("// DamageEffects, DamageScaling and DeathMessageType, by ordinal\n")
    for i, (name, _) in enumerate(effects):
        o.append(f"inline constexpr unsigned char kEffect{_ident(name)[1:]} = {i};\n")
    for i, name in enumerate(scalings):
        o.append(f"inline constexpr unsigned char kScaling{_ident(name)[1:]} = {i};\n")
    for i, name in enumerate(messages):
        o.append(f"inline constexpr unsigned char kMessage{_ident(name)[1:]} = {i};\n")
    o.append("""struct Type {
    std::string_view name;        // minecraft:...
    std::string_view message_id;  // "death.attack." + this
    unsigned long long tags;      // kTag*
    float exhaustion;             // what a hit of it costs a player's hunger
    unsigned char effects, scaling, death_message;
};
""")
    o.append(f"inline constexpr Type kTypes[kCount] = {{\n")
    for n in names:
        e = json.loads(data.zip.read(f"data/minecraft/damage_type/{n.split(':', 1)[1]}.json"))
        unknown = set(e) - {"message_id", "exhaustion", "scaling", "effects", "death_message_type"}
        if unknown:
            die(f"damage type {n}: fields {sorted(unknown)} that gen_damage does not know")
        bits = sum(1 << i for i, t in enumerate(tag_names) if ids[n] in tags[t])
        o.append(f'    {{"{n}", "{e["message_id"]}", 0x{bits:X}ull, {_float(e["exhaustion"])}, '
                 f'{[x[0] for x in effects].index(e.get("effects", "hurt"))}, {scalings.index(e["scaling"])}, '
                 f'{messages.index(e.get("death_message_type", "default"))}}},\n')
    o.append("};\n// DamageEffects.sound(): what a player sounds like when hurt so (sound_event ids)\n")
    o.append(f"inline constexpr unsigned short kEffectSound[{len(effects)}] = {{{', '.join(str(sound(f)) for _, f in effects)}}};\n")

    # ---- entity types
    types = {t["name"]: t for t in game["entities"]["types"]}
    entity_ids = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    full: dict[str, str] = {}
    for fq in game["entities"]["classes"]:
        full.setdefault(fq.rsplit(".", 1)[1], fq)
    living = {c for t in types.values() if "LivingEntity" in t["class"] for c in t["class"]}
    missing = sorted(c for c in living if c not in full)
    if missing:
        die(f"gamedata/entities.json has no class record for {missing}")
    declared = methods_of(version, [full[c] for c in living])
    entity_tag_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    etags = flatten_tags(data.tags("entity_type"), entity_tag_ids, "minecraft:entity_type")

    def tagged(tag: str) -> set[int]:
        return set(etags[f"minecraft:{tag}"])

    def variant(path: str, key: str) -> int:
        v = json.loads(data.zip.read(f"data/minecraft/{path}/classic.json"))
        name = v.get("adult_sounds", v)[key]
        return sounds[name.split(":", 1)[1]]

    def answer(method: str, chain: list[str]):
        """What `method` returns for an entity of this class chain: (wet, dry) sound ids, and whether wet is by the eyes."""
        for c in chain:
            if (c, method) not in declared:
                continue
            hand = SOUND_BY_HAND.get((method, c), "")
            if hand is None:
                continue                     # as its superclass
            if isinstance(hand, tuple) and hand[0] == "variant":
                s = variant(hand[1], hand[2])
                return s, s, False
            if isinstance(hand, tuple):
                return sound(hand[1]), sound(hand[2]), hand[0] == "eyes"
            if hand:
                return sound(hand), sound(hand), False
            ins = declared[(c, method)]
            if len(ins) == 2 and _field(ins[0]) and ins[1] == "areturn":
                s = sound(_field(ins[0]))
                return s, s, False
            die(f"{c}.{method} computes its sound, and gen_damage.SOUND_BY_HAND has no answer for it: {ins[:6]}")
        die(f"{chain[0]}: no class of it declares {method}")

    def fall_sounds(chain: list[str]) -> tuple[int, int]:
        for c in chain:
            ins = declared.get((c, "getFallSounds"))
            if ins is None:
                continue
            got = [_field(i) for i in ins if _field(i)]
            if len(got) != 2 or len(ins) != 6:
                die(f"{c}.getFallSounds is not one pair of sounds: {ins}")
            return sound(got[0]), sound(got[1])
        die(f"{chain[0]}: no getFallSounds")

    def constant(method: str, chain: list[str], by_hand: dict, kinds: str):
        for c in chain:
            ins = declared.get((c, method))
            if ins is None:
                continue
            if c in by_hand:
                return by_hand[c]
            m = re.match(r"(?:ldc(?:_w)?\s+#\d+\s+// float ([-\d.eE]+)f|fconst_(\d)|sipush\s+(\d+)|bipush\s+(\d+))$", ins[0]) if len(ins) == 2 else None
            if not m or ins[1] not in ("freturn", "ireturn"):
                die(f"{c}.{method} is no constant, and gen_damage has no answer for it ({kinds}): {ins[:6]}")
            return float(next(g for g in m.groups() if g is not None))
        die(f"{chain[0]}: no {method}")

    for (c, method) in declared:
        if method == "getVoicePitch" and c not in PITCH:
            die(f"{c}.getVoicePitch: gen_damage.PITCH has no word for it")
        if method == "canBreatheUnderwater" and c in YOUNG_BREATHE:
            ops = declared[(c, method)]
            if [op.split()[0] for op in ops] != ["aload_0", "invokevirtual", "ifeq", "iconst_1", "ireturn", "aload_0", "invokespecial",
                                                 "ireturn"] or "isBaby" not in ops[1]:
                die(f"{c}.canBreatheUnderwater is not 'if (isBaby()) return true; return super...': {ops} (gen_damage.YOUNG_BREATHE)")
        elif method == "canBreatheUnderwater" and c not in BREATHES_AS_TAG:
            die(f"{c}.canBreatheUnderwater: read it, then gen_damage.BREATHES_AS_TAG")
        if method == "canFreeze" and c not in FREEZES_AS_TAG | NEVER_FREEZES:
            die(f"{c}.canFreeze: read it, then gen_damage")
        if method == "isSensitiveToWater" and declared[(c, method)] not in (["iconst_0", "ireturn"], ["iconst_1", "ireturn"]):
            die(f"{c}.isSensitiveToWater is no constant")
        # (LivingEntity's draws by its oxygen_bonus: Game::breathe. Any other is "return currentSupply" or is read.)
        if method == "decreaseAirSupply" and c != "LivingEntity" and declared[(c, method)] != ["iload_1", "ireturn"]:
            die(f"{c}.decreaseAirSupply is its own and not 'return currentSupply': read it, then Game::breathe")

    airs = {c for c in living if c != "LivingEntity" and re.search(
        r"\b(?:handleAirSupply|increaseAirSupply)\(", mcgen.javap_text(version, ["-p"], [full[c]]))} if living else set()
    if airs != set(GILLS):
        die(f"gen_damage.GILLS: the classes that declare handleAirSupply or increaseAirSupply are {sorted(airs)}")
    for c, (_, digest) in GILLS.items():
        if (now := _air_digest(version, full[c])) != digest:
            die(f"{c}'s handleAirSupply is not the one Game::gasp was written from ({now}, gen_damage.GILLS has {digest}): read it")
    flag = {name: 1 << i for i, (name, _) in enumerate(ENTITY_FLAGS)}
    fall_immune, breathes, undead = tagged("fall_damage_immune"), tagged("can_breathe_under_water"), tagged("undead")
    freeze_immune, freeze_extra = tagged("freeze_immune_entity_types"), tagged("freeze_hurts_extra_types")
    rows = {}
    for name, t in types.items():
        eid = entity_ids[name.split(":", 1)[1]]
        chain = t["class"]
        if "LivingEntity" not in chain:
            rows[eid] = (name, None)
            continue
        hurt, death = answer("getHurtSound", chain), answer("getDeathSound", chain)
        small, big = fall_sounds(chain)
        volume = constant("getSoundVolume", chain, VOLUME_BY_HAND, "VOLUME_BY_HAND")
        air = constant("getMaxAirSupply", chain, {}, "its air")
        pitch = next(PITCH[c] for c in chain if (c, "getVoicePitch") in declared)
        f = 0
        f |= flag["kFallImmune"] if eid in fall_immune else 0
        f |= flag["kBreathesWater"] if eid in breathes else 0
        f |= flag["kFreezeImmune"] if eid in freeze_immune or set(chain) & NEVER_FREEZES else 0
        f |= flag["kFreezeHurtsExtra"] if eid in freeze_extra else 0
        f |= flag["kUndead"] if eid in undead else 0
        sensitive = next(declared[(c, "isSensitiveToWater")] for c in chain if (c, "isSensitiveToWater") in declared)
        f |= flag["kWaterSensitive"] if sensitive[0] == "iconst_1" else 0
        f |= flag["kWetByEyes"] if hurt[2] or death[2] else 0
        f |= flag["kKeepsAir"] if next(c for c in chain if (c, "decreaseAirSupply") in declared) != "LivingEntity" else 0
        gills = next((GILLS[c][0] for c in chain if c in GILLS), "kGillsNone")
        rows[eid] = (name, (hurt[0], hurt[1], death[0], death[1], small, big, volume, int(air), pitch, f, gills,
                           "true" if set(chain) & YOUNG_BREATHE else "false"))
    if sorted(rows) != list(range(len(entity_ids))):
        die("gamedata/entities.json does not list every entity type")
    o.append("\n// ---- what an entity type says of being hurt\n")
    for name, why in ENTITY_FLAGS:
        o.append(f"inline constexpr unsigned char {name} = 0x{flag[name]:X};  // {why}\n")
    o.append("// LivingEntity.getVoicePitch, of the classes that have their own (gen_damage.PITCH)\n")
    for i, name in enumerate(PITCHES):
        o.append(f"inline constexpr unsigned char {name} = {i};\n")
    o.append("// How it breathes (gen_damage.GILLS)\n")
    for i, (name, why) in enumerate(GILL_KINDS):
        o.append(f"inline constexpr unsigned char {name} = {i};  // {why}\n")
    o.append("""struct Entity {
    // getHurtSound and getDeathSound - while it is in water, and out of it (the same, for nearly all) -
    // and getFallSounds: sound_event ids
    unsigned short hurt_wet, hurt, death_wet, death, fall_small, fall_big;
    unsigned short max_air;  // Entity.getMaxAirSupply()
    float volume;            // LivingEntity.getSoundVolume()
    unsigned char pitch;     // kPitch*
    unsigned char flags;
    unsigned char gills;     // kGills*
    bool young_breathe;      // a young one breathes water, whatever its flags say (LivingEntity.canBreatheUnderwater: a happy ghast's)
};
""")
    o.append("inline constexpr Entity kEntity[entity_type::kCount] = {\n")
    for i in range(len(rows)):
        name, r = rows[i]
        if r is None:
            o.append(f"    {{}},  // {name.split(':', 1)[1]}\n")
            continue
        o.append(f"    {{{r[0]}, {r[1]}, {r[2]}, {r[3]}, {r[4]}, {r[5]}, {r[7]}, {_float(r[6])}, {r[8]}, 0x{r[9]:X}, {r[10]}, {r[11]}}},  "
                 f"// {name.split(':', 1)[1]}\n")
    o.append("};\n\n")
    # LivingEntity.canFreeze: what is worn of #freeze_immune_wearables keeps the frost off.
    item_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:item"]["entries"].items()}
    warm = sorted(flatten_tags(data.tags("item"), item_ids, "minecraft:item")["minecraft:freeze_immune_wearables"])
    o.append("// #freeze_immune_wearables: item ids. One of them in an armor slot, and its wearer does not freeze.\n")
    o.append(f"inline constexpr unsigned short kFreezeImmuneWearables[] = {{{', '.join(str(i) for i in warm)}}};\n")
    o.append("\n}  // namespace proto::gen::damage\n")
    return "".join(o)
