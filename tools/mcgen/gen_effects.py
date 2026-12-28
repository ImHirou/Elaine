# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: mob effects - what each of them is, who is not affected by which, what a potion holds.

Emitted file:
  effects.hpp   the registry (minecraft:mob_effect) with an id constant an effect; kInfo: what an effect
                was built with - which class it is (its kind: the server has a case a class), its category
                and colour, the particle it shows, the sound it is heard by, the attribute modifiers it
                adds (MobEffect.attributeModifiers: amount times the amplifier and one); kImmune: the
                effects an entity type cannot have (LivingEntity.canBeAffected and what overrides it);
                kInverted: whom healing harms; kPotions: the effects of every entry of minecraft:potion and the
                potion tags it is in; kParticleOptions: what every particle type carries besides its type.

Inputs: gamedata/registries.json (the effects and potions as the game built them), entities.json (class
chains), statics.json; the jar's classes for what no dump has - the particle an effect is constructed with,
which entity classes say no to which effect - and its entity tags.

What an effect DOES is code (server/entities/effects.cpp), written from its class: a class that is new stops this
generator, and so does a field of one that it has no column for.
"""
from __future__ import annotations

import json
import re
import struct
from pathlib import Path

import gen_tags
import mcgen
from mcgen import die

REGISTRY = "minecraft:mob_effect"
PACKAGE = "net.minecraft.world.effect."
# The class of an effect -> its kind. HealOrHarmMobEffect is two: by its isHarm.
KINDS = {
    "MobEffect": "kKindPlain",
    "PoisonMobEffect": "kKindPoison",
    "WitherMobEffect": "kKindWither",
    "RegenerationMobEffect": "kKindRegeneration",
    "HungerMobEffect": "kKindHunger",
    "AbsorptionMobEffect": "kKindAbsorption",
    "HealOrHarmMobEffect": None,
    "SaturationMobEffect": "kKindSaturation",
    "BadOmenMobEffect": "kKindBadOmen",
    "RaidOmenMobEffect": "kKindRaidOmen",
    "InfestedMobEffect": "kKindInfested",
    "OozingMobEffect": "kKindOozing",
    "WeavingMobEffect": "kKindWeaving",
    "WindChargedMobEffect": "kKindWindCharged",
    "FreezingMobEffect": "kKindFreezing",
}
KIND_ORDER = ["kKindPlain", "kKindPoison", "kKindWither", "kKindRegeneration", "kKindHunger", "kKindAbsorption", "kKindHeal", "kKindHarm", "kKindSaturation",
              "kKindBadOmen", "kKindRaidOmen", "kKindInfested", "kKindOozing", "kKindWeaving", "kKindWindCharged",
              "kKindFreezing"]
FIELDS = {"attributeModifiers", "category", "color", "blendInDurationTicks", "blendOutDurationTicks", "blendOutAdvanceTicks",
          "requiredFeatures", "soundOnAdded", "isHarm", "chanceToSpawn"}
CATEGORIES = ["BENEFICIAL", "HARMFUL", "NEUTRAL"]          # MobEffectCategory, by ordinal
# The particle an effect is constructed with where it is not the coloured swirl (MobEffect's
# three-argument constructor): effect -> ParticleTypes field. Held to the classes below.
PARTICLES = {
    "minecraft:trial_omen": "TRIAL_OMEN",
    "minecraft:raid_omen": "RAID_OMEN",
    "minecraft:wind_charged": "SMALL_GUST",
    "minecraft:weaving": "ITEM_COBWEB",
    "minecraft:oozing": "ITEM_SLIME",
    "minecraft:infested": "INFESTED",
    "minecraft:freezing": "FREEZING",
}
# LivingEntity.canBeAffected: an effect and the tag of the entity types that cannot have it, in the order they are asked in.
TAG_IMMUNITY = [("IMMUNE_TO_INFESTED", "INFESTED"), ("IMMUNE_TO_FREEZING", "FREEZING"), ("IMMUNE_TO_OOZING", "OOZING"),
                ("IMMUNE_TO_REGENERATION", "REGENERATION"), ("IMMUNE_TO_POISON", "POISON"), ("IMMUNE_TO_WITHER", "WITHER"),
                ("IMMUNE_TO_WEAKNESS", "WEAKNESS")]
# The tags of potions that code asks (AbstractThrownPotion: PotionTags) -> the bit of Potion::tags.
POTION_TAGS = ["douses_fire", "hurts_water_sensitive_entities", "extinguishes_entities", "rehydrates_axolotls"]
# ParticleTypes: the class of a type's options -> what the server knows it as (server/save/particle_tags.cpp has a case each: the
# option's codec both ways). A class that is new stops the generator.
PARTICLE_OPTIONS = {
    None: "kOptionNone",                                  # a SimpleParticleType: nothing
    "BlockParticleOption": "kOptionBlock",                # block_state
    "ColorParticleOption": "kOptionColor",                # color: ARGB
    "PowerParticleOption": "kOptionPower",                # power
    "SpellParticleOption": "kOptionSpell",                # color, power
    "DustParticleOptions": "kOptionDust",                 # color, scale
    "DustColorTransitionOptions": "kOptionDustTransition",  # from_color, to_color, scale
    "SculkChargeParticleOptions": "kOptionRoll",          # roll
    "ShriekParticleOption": "kOptionDelay",               # delay
    "ItemParticleOption": "kOptionItem",                  # item
    "VibrationParticleOption": "kOptionVibration",        # destination, arrival_in_ticks
    "TrailParticleOption": "kOptionTrail",                # target, color, duration
    "GeyserParticleOptions": "kOptionGeyser",             # water_blocks
    "GeyserBaseParticleOptions": "kOptionGeyserBase",     # water_blocks, burst_impulse_base
    "WaterCurrentDownParticleOptions": "kOptionCurrentDown",  # radius
    "BubbleColumnUpParticleOptions": "kOptionColumnUp",   # pop_chance
}
PARTICLE_OPTION_ORDER = ["kOptionNone", "kOptionBlock", "kOptionColor", "kOptionPower", "kOptionSpell", "kOptionDust",
                         "kOptionDustTransition", "kOptionRoll", "kOptionDelay", "kOptionItem", "kOptionVibration", "kOptionTrail",
                         "kOptionGeyser", "kOptionGeyserBase", "kOptionCurrentDown", "kOptionColumnUp"]
# Entity classes with an addEffect of their own that is "return false": nothing is ever added.
NEVER_AFFECTED = {"WitherBoss", "EnderDragon"}


def _ident(name: str) -> str:
    return "k" + "".join(p[:1].upper() + p[1:] for p in re.split(r"[_.:/]", name.split(":", 1)[-1]) if p)


def _double(x: float) -> str:
    r = repr(float(x))
    return r if ("." in r or "e" in r) else r + ".0"


def _methods(version: str, classes: list[str], wanted: set[str]) -> dict[tuple[str, str], list[list[str]]]:
    """{(short class, method): the instructions of each overload it declares} (javap -p -c)."""
    out: dict[tuple[str, str], list[list[str]]] = {}
    current = body = None
    for line in mcgen.javap_text(version, ["-p", "-c"], sorted(classes)).splitlines():
        m = re.match(r"^(?:public |protected |private |abstract |final |static )*(?:class|interface|enum) ([\w.$]+)", line)
        if m:
            current, body = m.group(1).rsplit(".", 1)[1], None
            continue
        m = re.match(r"^  (?:[\w.$<>\[\], ]+ )?([\w.$<>]+)\(.*\)(?: throws .*)?;$", line)
        if m or line.startswith("  static {}"):
            name = m.group(1).rsplit(".", 1)[-1] if m else "<clinit>"   # (a constructor is printed by its class's full name)
            body = None
            if name in wanted or (name == current and "<init>" in wanted):
                body = []
                out.setdefault((current, "<init>" if name == current else name), []).append(body)
            continue
        if body is not None and re.match(r"^\s+\d+: ", line):
            body.append(re.sub(r"^\s+\d+: ", "", line).strip())
    return out


def _fields(instructions: list[str], owner: str) -> list[str]:
    return [m.group(1) for i in instructions if (m := re.search(rf"getstatic\s+#\d+\s+// Field (?:[\w/$]+/)?{owner}\.(\w+):", i))]


def effect_ids(version: str) -> dict[str, str]:
    """MobEffectIds: field -> the effect's name, off its static initializer ("name", create, putstatic)."""
    out, name = {}, None
    body = _methods(version, [PACKAGE + "MobEffectIds"], {"<clinit>"}).get(("MobEffectIds", "<clinit>"))
    if not body:
        die("gen_effects: MobEffectIds has no static initializer to read")
    for line in body[0]:
        if m := re.search(r"ldc(?:_w)?\s+#\d+\s+// String (\S+)", line):
            name = "minecraft:" + m.group(1)
        elif (m := re.search(r"putstatic\s+#\d+\s+// Field (\w+):", line)) and name:
            out[m.group(1)], name = name, None
    return out


def effect_fields(version: str) -> dict[str, str]:
    """MobEffects: field -> the effect's name, off the static initializer (MobEffectIds.NAME, ..., register, putstatic)."""
    out, name, ids = {}, None, effect_ids(version)
    body = _methods(version, [PACKAGE + "MobEffects"], {"<clinit>"}).get(("MobEffects", "<clinit>"))
    if not body:
        die("gen_effects: MobEffects has no static initializer to read")
    for line in body[0]:
        if f := _fields([line], "MobEffectIds"):
            name = ids[f[0]]
        elif (m := re.search(r"putstatic\s+#\d+\s+// Field (\w+):Lnet/minecraft/core/Holder;", line)) and name:
            out[m.group(1)], name = name, None
    return out


def particle_options(version: str, particles: dict[str, int]) -> list[str]:
    """What each particle type carries, by id: the type argument of its field of ParticleTypes (javap -p)."""
    out: dict[str, str] = {}    # by the field's name
    for line in mcgen.javap_text(version, ["-p"], ["net.minecraft.core.particles.ParticleTypes"]).splitlines():
        m = re.match(r"^  public static final net\.minecraft\.core\.particles\.(SimpleParticleType|ParticleType<[\w.$]+\.([\w$]+)>) (\w+);$", line)
        if not m:
            continue
        if m.group(2) not in PARTICLE_OPTIONS:
            die(f"gen_effects: ParticleTypes.{m.group(3)} carries a {m.group(2)} - read its codec, then give PARTICLE_OPTIONS a word for it")
        out[m.group(3)] = PARTICLE_OPTIONS[m.group(2)]
    # A field's particle: "NAME = register("name", ...)", off the static initializer (two of them go by other names).
    named, name = {}, None
    for line in _methods(version, ["net.minecraft.core.particles.ParticleTypes"], {"<clinit>"})[("ParticleTypes", "<clinit>")][0]:
        if m := re.search(r"ldc(?:_w)?\s+#\d+\s+// String (\S+)", line):
            name = "minecraft:" + m.group(1)
        elif (m := re.search(r"putstatic\s+#\d+\s+// Field (\w+):", line)) and name:
            named[name], name = m.group(1), None
    if set(named) != set(particles) or set(named.values()) != set(out):
        die(f"gen_effects: ParticleTypes registers {sorted(set(named) ^ set(particles))} otherwise than its static initializer is read")
    return [out[named[name]] for name in sorted(particles, key=particles.get)]


def emit(hdr: str, version: str, d: Path, data, static_regs: dict, game: dict, flatten_tags) -> str:
    regs = json.loads((d / "gamedata" / "registries.json").read_text())
    entries = sorted(regs.get(REGISTRY) or die(f"gamedata/registries.json has no {REGISTRY} - run: mcgen.py gamedata"),
                     key=lambda e: e["id"])
    reported = {n: e["protocol_id"] for n, e in static_regs[REGISTRY]["entries"].items()}
    if {e["name"]: e["id"] for e in entries} != reported or [e["id"] for e in entries] != list(range(len(entries))):
        die(f"{REGISTRY}: gamedata and Mojang's registries.json do not name the same ids")
    if len(entries) > 64:
        die(f"{REGISTRY} has {len(entries)} entries: entity::Effects keeps which an entity has in 64 bits")
    ids = {e["name"]: e["id"] for e in entries}
    attributes = {n: e["protocol_id"] for n, e in static_regs["minecraft:attribute"]["entries"].items()}
    sounds = {n: e["protocol_id"] for n, e in static_regs["minecraft:sound_event"]["entries"].items()}
    particles = {n: e["protocol_id"] for n, e in static_regs["minecraft:particle_type"]["entries"].items()}
    ops = {o["name"]: o["id"] for o in game["enums"]["net.minecraft.world.entity.ai.attributes.AttributeModifier$Operation"]}

    # ---- the particle of an effect: MobEffects' own initializer names it, or the constructor of the effect's class
    by_field = effect_fields(version)
    if set(by_field.values()) != set(ids):
        die("gen_effects: MobEffects is not registered the way its static initializer is read")
    classes = sorted({c for e in entries for c in e["class"]})
    declared = _methods(version, [PACKAGE + c for c in classes] + [PACKAGE + "MobEffects"], {"<init>", "<clinit>"})
    found: dict[str, str] = {}
    name, id_fields = None, effect_ids(version)
    for line in declared[("MobEffects", "<clinit>")][0]:      # (MobEffectIds.NAME, new X(category, colour, ParticleTypes.Y), ...)
        if f := _fields([line], "MobEffectIds"):
            name = id_fields[f[0]]
        elif (f := _fields([line], "ParticleTypes")) and name:
            found[name] = f[0]
    for e in entries:
        own = [f for body in declared.get((e["class"][0], "<init>"), []) for f in _fields(body, "ParticleTypes")]
        if e["class"][0] != "MobEffect" and own:
            if len(set(own)) != 1 or e["name"] in found:
                die(f"{e['name']}: {e['class'][0]} is constructed with the particles {own} - which is it shown by?")
            found[e["name"]] = own[0]
    if found != PARTICLES:
        die(f"gen_effects: the particles effects are constructed with are {found}, PARTICLES says {PARTICLES}")
    for field in set(PARTICLES.values()):
        if "minecraft:" + field.lower() not in particles:
            die(f"gen_effects: ParticleTypes.{field} is no particle of the registry by that name")

    info, modifiers = [], []
    for e in entries:
        f, cls = e["fields"], e["class"][0]
        if set(f) - FIELDS:
            die(f"{e['name']}: fields the table has no column for: {sorted(set(f) - FIELDS)}")
        if cls not in KINDS or e["class"][-1] != "MobEffect":
            die(f"{e['name']}: a {cls} - read the class, give server/entities/effects.cpp a case and KINDS a word")
        kind = KINDS[cls] or ("kKindHarm" if f["isHarm"] else "kKindHeal")
        instantaneous = "InstantaneousMobEffect" in e["class"]
        if f["category"] not in CATEGORIES:
            die(f"{e['name']}: the category {f['category']}")
        first = len(modifiers)
        for attribute, m in f["attributeModifiers"].items():
            if attribute not in attributes or m["operation"] not in ops:
                die(f"{e['name']}: a modifier of {attribute} by {m['operation']}")
            modifiers.append((attributes[attribute], ops[m["operation"]], m["amount"], m["id"], e["name"]))
        sound = f.get("soundOnAdded")
        if sound is not None and sound not in sounds:
            die(f"{e['name']}: heard by {sound}, which is no sound event")
        particle = particles["minecraft:" + PARTICLES[e["name"]].lower()] if e["name"] in PARTICLES else None
        info.append((e["name"], kind, instantaneous, CATEGORIES.index(f["category"]), f["color"], particle,
                     sounds[sound] if sound else None, first, len(modifiers) - first))
    infested = next(e for e in entries if e["class"][0] == "InfestedMobEffect")["fields"]["chanceToSpawn"]

    # ---- who is not affected: the tags of LivingEntity.canBeAffected, and the classes with their own word
    types = {t["name"]: t for t in game["entities"]["types"]}
    type_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    full: dict[str, str] = {}
    for fq in game["entities"]["classes"]:
        full.setdefault(fq.rsplit(".", 1)[1], fq)
    living = sorted({c for t in types.values() if "LivingEntity" in t["class"] for c in t["class"] if c in full})
    said = _methods(version, [full[c] for c in living], {"canBeAffected", "addEffect"})
    base = said.get(("LivingEntity", "canBeAffected"))
    if not base or _fields(base[0], "EntityTypeTags") != [t for t, _ in TAG_IMMUNITY] or \
            _fields(base[0], "MobEffects") != [effect for _, effect in TAG_IMMUNITY]:
        die("gen_effects: LivingEntity.canBeAffected asks other tags or effects than TAG_IMMUNITY has")
    if own_can := sorted(c for c, m in said if m == "canBeAffected" and c != "LivingEntity"):
        die(f"gen_effects: the classes {own_can} have a canBeAffected of their own")
    own_add = {c for (c, m), bodies in said.items() if m == "addEffect" and c != "LivingEntity"}
    if own_add != NEVER_AFFECTED or any(said[(c, "addEffect")] != [["iconst_0", "ireturn"]] for c in own_add):
        die(f"gen_effects: the classes with an addEffect of their own are {sorted(own_add)}: read them")
    tags = gen_tags.tags

    def bit(field: str) -> int:
        return 1 << ids[by_field[field]]

    if len(ids) > 63:
        die("gen_effects: kImmune has a bit an effect, and one more")
    chain_of = [c for _, c in sorted((tid, types[name]["class"]) for name, tid in type_ids.items())]
    lives = ["LivingEntity" in chain for chain in chain_of]
    tags.table("effect::kImmune", len(type_ids), of="entity_type", width=8)
    immune = [1 << 63 if set(chain) & NEVER_AFFECTED else 0 for chain in chain_of]
    for tag, effect in TAG_IMMUNITY:
        own = tags.column("effect::kImmune", bit(effect), [
            ("entity_type", tag.lower(), [bit(effect) if living else 0 for living in lives]), (None, None, 0)])
        immune = [a | b for a, b in zip(immune, own)]

    # ---- potions: the effects of each, as MobEffectInstances
    potions = sorted(regs.get("minecraft:potion") or die("gamedata/registries.json has no minecraft:potion"),
                     key=lambda e: e["id"])
    if {e["name"]: e["id"] for e in potions} != {n: e["protocol_id"] for n, e in static_regs["minecraft:potion"]["entries"].items()}:
        die("minecraft:potion: gamedata and Mojang's registries.json do not name the same ids")
    if [e["id"] for e in potions] != list(range(len(potions))):
        die("minecraft:potion: its ids are not 0..n-1")
    tags.table("effect::kPotions", len(potions), of="potion", first="effect::kPotions[0].tags")
    potion_tags = [tags.column("effect::kPotions", 1 << i, [("potion", tag, 1 << i), (None, None, 0)]) for i, tag in enumerate(POTION_TAGS)]
    instances, potion_rows = [], []
    for p in potions:
        first = len(instances)
        for x in p["fields"]["effects"]:
            if set(x) - {"id", "duration", "amplifier", "ambient", "show_particles", "show_icon"} or x["id"] not in ids:
                die(f"potion {p['name']}: an effect the table has no column for: {x}")
            visible = x.get("show_particles", True)
            flags = (1 if x.get("ambient", False) else 0) | (2 if visible else 0) | (4 if x.get("show_icon", visible) else 0)
            instances.append((ids[x["id"]], x.get("amplifier", 0), x.get("duration", 0), flags, p["name"]))
        potion_rows.append((first, len(instances) - first, sum(bits[p["id"]] for bits in potion_tags), p["name"]))

    statics = game["statics"]
    intervals = {}
    for cls in ("PoisonMobEffect", "WitherMobEffect"):
        v = statics.get(PACKAGE + cls, {}).get("DAMAGE_INTERVAL")
        if not isinstance(v, int):
            die(f"gamedata/statics.json: {cls}.DAMAGE_INTERVAL is no int any more - read the class")
        intervals[cls] = v

    o = [hdr, """
#include <string_view>

#include "tag_sets.hpp"

// Mob effects (tools/mcgen/gen_effects.py): minecraft:mob_effect as the game built it.
namespace proto::gen::effect {

"""]
    for name, i in sorted(ids.items(), key=lambda x: x[1]):
        o.append(f"inline constexpr unsigned {_ident(name)} = {i};\n")
    o.append(f"inline constexpr unsigned kCount = {len(ids)};\n\n// The class of an effect: what its tick, its beginning and its holder's end do (server/entities/effects.cpp)\n")
    for i, k in enumerate(KIND_ORDER):
        o.append(f"inline constexpr unsigned char {k} = {i};\n")
    o.append("// MobEffectCategory, by ordinal\n")
    for i, c in enumerate(CATEGORIES):
        o.append(f"inline constexpr unsigned char kCategory{c[:1] + c[1:].lower()} = {i};\n")
    o.append(f"""inline constexpr unsigned short kNone = 0xFFFF;
inline constexpr unsigned kColouredParticle = {particles['minecraft:entity_effect']};  // ParticleTypes.ENTITY_EFFECT: a ColorParticleOption
inline constexpr unsigned kAmbientAlpha = {statics.get(PACKAGE + 'MobEffect', {}).get('AMBIENT_ALPHA', 38)};          // MobEffect.AMBIENT_ALPHA
inline constexpr int kPoisonInterval = {intervals['PoisonMobEffect']};          // PoisonMobEffect.DAMAGE_INTERVAL
inline constexpr int kWitherInterval = {intervals['WitherMobEffect']};          // WitherMobEffect.DAMAGE_INTERVAL
inline constexpr float kInfestedChance = {_double(struct.unpack('>f', struct.pack('>f', infested))[0])}f;      // InfestedMobEffect.chanceToSpawn

// MobEffect.AttributeTemplate: "new AttributeModifier(id, amount * (amplifier + 1), operation)".
struct Modifier {{
    unsigned char attribute;  // an attribute id
    unsigned char operation;  // AttributeModifier.Operation
    double amount;
    std::string_view id;
}};
inline constexpr Modifier kModifiers[{len(modifiers)}] = {{
""")
    for attribute, op, amount, mid, name in modifiers:
        o.append(f'    {{{attribute}, {op}, {_double(amount)}, "{mid}"}},  // {name.split(":", 1)[1]}\n')
    o.append("""};

struct Info {
    std::string_view name;            // minecraft:speed
    std::string_view description_id;  // effect.minecraft.speed (MobEffect.getDescriptionId)
    unsigned colour;                  // MobEffect.getColor: 0xRRGGBB
    unsigned short particle;          // the particle type it is shown by where that is not the coloured one; else kNone
    unsigned short sound;             // MobEffect.soundOnAdded: a sound event, or kNone
    unsigned char kind;
    unsigned char category;
    bool instantaneous;               // InstantaneousMobEffect
    unsigned char first_modifier, modifiers;  // rows of kModifiers
};
""")
    o.append(f"inline constexpr Info kInfo[kCount] = {{\n")
    for name, kind, instantaneous, category, colour, particle, sound, first, count in info:
        path = name.split(":", 1)[1]
        o.append(f'    {{"{name}", "effect.minecraft.{path}", 0x{colour:06X}, {"kNone" if particle is None else particle}, '
                 f'{"kNone" if sound is None else sound}, {kind}, {category}, {"true" if instantaneous else "false"}, '
                 f'{first}, {count}}},\n')
    o.append(f"""}};

// LivingEntity.canBeAffected, by entity type: a bit an effect it cannot have (by the tag of each: #immune_to_infested,
// #immune_to_freezing, #immune_to_oozing, #immune_to_regeneration, #immune_to_poison, #immune_to_wither, #immune_to_weakness).
// kNeverAffected: it answers every addEffect with no - the wither, the dragon -, whatever canBeAffected says: that they are asked
// by what gives an instant effect without addEffect (AreaEffectCloud.serverTick).
inline constexpr unsigned long long kNeverAffected = 1ull << 63;
inline constexpr unsigned long long kImmune[{len(immune)}] = {{
""")
    for i in range(0, len(immune), 6):
        o.append("    " + ", ".join(f"0x{w:X}ull" for w in immune[i:i + 6]) + ",\n")
    o.append("};\n" + tags.named("kInverted", "entity_type", "inverted_healing_and_harm", "Healing harms it and harming heals."))
    o.append("""
// A MobEffectInstance as data has it. flags: 1 ambient, 2 visible (show_particles), 4 show_icon.
struct Instance {
    unsigned char effect, amplifier, flags;
    int duration;
};
""")
    o.append(f"inline constexpr Instance kPotionEffects[{max(len(instances), 1)}] = {{\n")
    for effect, amplifier, duration, flags, name in instances:
        o.append(f"    {{{effect}, {amplifier}, {flags}, {duration}}},  // {name.split(':', 1)[1]}\n")
    o.append(f"}};\n// minecraft:potion, by id: its effects are rows [first, first + count) of kPotionEffects.\n"
             "// `tags`: which of the potion tags that are asked for it is in.\n" +
             "".join(f"inline constexpr unsigned char {_ident('minecraft:potion_' + tag)} = {1 << i};  // #{tag}\n"
                     for i, tag in enumerate(POTION_TAGS)) +
             f"struct Potion {{\n    unsigned short first, count;\n    unsigned char tags;\n}};\n"
             f"inline constexpr unsigned kPotionCount = {len(potion_rows)};\ninline constexpr Potion kPotions[kPotionCount] = {{\n")
    for first, count, tags, name in potion_rows:
        o.append(f"    {{{first}, {count}, {tags}}},  // {name.split(':', 1)[1]}\n")
    options = particle_options(version, particles)
    o.append("};\n\n// What a particle type carries besides its type (ParticleOptions), by particle type.\n"
             f"enum : unsigned char {{ {', '.join(PARTICLE_OPTION_ORDER)} }};\n"
             f"inline constexpr unsigned kParticleTypeCount = {len(options)};\n"
             f"inline constexpr unsigned char kParticleOptions[kParticleTypeCount] = {{\n")
    for i in range(0, len(options), 8):
        o.append("    " + ", ".join(str(PARTICLE_OPTION_ORDER.index(x)) for x in options[i:i + 8]) + ",\n")
    o.append("};\n\n}  // namespace proto::gen::effect\n")
    return "".join(o)
