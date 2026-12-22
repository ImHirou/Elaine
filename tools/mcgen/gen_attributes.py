# SPDX-License-Identifier: GPL-3.0-or-later
"""Entity attributes: the registry, what every living entity type starts with, the modifiers the game's own code adds.

Emitted file:
  attributes.hpp      minecraft:attribute in registry order (the id on the wire) - name, description id, default,
                      range, whether clients are told; the suppliers of DefaultAttributes, one row for all the
                      entity types that share it; AttributeModifier.Operation; the modifiers that are static
                      fields of LivingEntity, ServerPlayer and Mob. Include through src/entity/attributes.hpp.

Inputs: gamedata/registries.json, entities.json, enums.json and statics.json (`mcgen.py gamedata`), and
reports/registries.json for the ids.
"""
from __future__ import annotations

import json
import math
from pathlib import Path

import gen_mobs
from mcgen import die

REGISTRY = "minecraft:attribute"
OPERATION = "net.minecraft.world.entity.ai.attributes.AttributeModifier$Operation"

# The modifiers the server's own code puts on an entity, by the static field that holds each: (class, field,
# the attribute it goes on - which is in the method that adds it, not in the field).
MODIFIERS = [
    ("kSprinting", "net.minecraft.world.entity.LivingEntity", "SPEED_MODIFIER_SPRINTING", "movement_speed"),
    ("kCreativeBlockRange", "net.minecraft.server.level.ServerPlayer", "CREATIVE_BLOCK_INTERACTION_RANGE_MODIFIER",
     "block_interaction_range"),
    ("kCreativeEntityRange", "net.minecraft.server.level.ServerPlayer", "CREATIVE_ENTITY_INTERACTION_RANGE_MODIFIER",
     "entity_interaction_range"),
    ("kWaypointCrouch", "net.minecraft.server.level.ServerPlayer", "WAYPOINT_TRANSMIT_RANGE_CROUCH_MODIFIER",
     "waypoint_transmit_range"),
]
# What no supplier says: a cube's size sets bases of its own wherever one is made or read. AbstractCubeMob.setSize:
# "getAttribute(MOVEMENT_SPEED).setBaseValue(0.2f + 0.1f * (float) actualSize)", and MAX_HEALTH by setCubeMobHealth:
# "actualSize * actualSize", of a sulfur cube "4 * actualSize". Behind it Slime.setSize and MagmaCube.setSize: "ATTACK_DAMAGE
# ... actualSize" (an attribute that a sulfur cube has not), and a magma cube's "ARMOR ... size * 3". Every one of them is of
# size one here - its `Size` is not kept, and a tag that names none says one (getIntOr("Size", 0) + 1) - so these are what such
# an entity is made with: a slime and a magma cube one health, which is what a frog's tongue takes, a sulfur cube four.
# {type: {attribute: base}} of every type that is an AbstractCubeMob, held to the digests of the classes.
SMALLEST_CUBE = {
    "minecraft:slime": {"minecraft:max_health": 1.0, "minecraft:movement_speed": 0.30000001192092896,
                        "minecraft:attack_damage": 1.0},
    "minecraft:magma_cube": {"minecraft:max_health": 1.0, "minecraft:movement_speed": 0.30000001192092896,
                             "minecraft:attack_damage": 1.0, "minecraft:armor": 3.0},
    "minecraft:sulfur_cube": {"minecraft:max_health": 4.0, "minecraft:movement_speed": 0.30000001192092896},
}
CUBES = {"AbstractCubeMob": "5fb4a00075ae", "Slime": "f817641911be", "MagmaCube": "3df148ebb676", "SulfurCube": "d34a63476173"}
# ...and the ids of those whose amount is drawn when they are made.
MODIFIER_IDS = [("kRandomSpawnBonus", "net.minecraft.world.entity.Mob", "RANDOM_SPAWN_BONUS_ID")]


def _ident(name: str) -> str:
    return "k" + "".join(p[:1].upper() + p[1:] for p in name.split(":", 1)[1].split("_") if p)


def _double(x: float) -> str:
    if not math.isfinite(x):
        die(f"attributes: {x!r} is no number a table can hold")
    r = repr(float(x))
    return r if ("." in r or "e" in r) else r + ".0"


def emit(header: str, version: str, d: Path, static_regs: dict, game: dict) -> str:
    path = d / "gamedata" / "registries.json"
    if not path.exists():
        die("gamedata/registries.json is missing - run: mcgen.py gamedata")
    entries = json.loads(path.read_text()).get(REGISTRY)
    if not entries:
        die(f"gamedata/registries.json has no {REGISTRY} - run: mcgen.py gamedata")
    entries = sorted(entries, key=lambda e: e["id"])
    reported = {n: e["protocol_id"] for n, e in static_regs[REGISTRY]["entries"].items()}
    if {e["name"]: e["id"] for e in entries} != reported or [e["id"] for e in entries] != list(range(len(entries))):
        die(f"{REGISTRY}: gamedata and Mojang's registries.json do not name the same ids")
    if len(entries) > 40:
        # entity::Attributes keeps a set of them in 40 bits of a word (src/entity/attributes.hpp: Head).
        die(f"{REGISTRY} has {len(entries)} entries: entity::Attributes::Head holds 40")
    info = []
    for e in entries:
        f = e["fields"]
        if e["class"][0] != "RangedAttribute":
            die(f"{e['name']}: a {e['class'][0]} - read its sanitizeValue, then teach gen_attributes and entity::sanitize")
        for key in ("defaultValue", "minValue", "maxValue", "syncable", "descriptionId"):
            if key not in f:
                die(f"{e['name']}: gamedata has no {key} for it")
        if not f["minValue"] <= f["defaultValue"] <= f["maxValue"]:
            die(f"{e['name']}: its default is outside its range")
        info.append((e["name"], f["descriptionId"], f["defaultValue"], f["minValue"], f["maxValue"], bool(f["syncable"])))
    ids = {name: i for i, (name, *_) in enumerate(info)}

    ops = game["enums"].get(OPERATION)
    if not ops or [o.get("id") for o in ops] != list(range(len(ops))) or len(ops) != 3:
        die(f"gamedata/enums.json: {OPERATION} is not three operations with the ids 0..2 any more")
    op_ids = {o["serialized"]: o["id"] for o in ops}

    for cls, digest in CUBES.items():
        if (now := gen_mobs._digest(version, f"net.minecraft.world.entity.monster.cubemob.{cls}")) != digest:
            die(f"{cls} is not the one that was read ({now}): read its setSize, then gen_attributes.SMALLEST_CUBE")

    # ---- suppliers: one row for every set of bases, in the order the entity types first name it
    type_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:entity_type"]["entries"].items()}
    types = {t["name"]: t for t in game["entities"]["types"]}
    if set(types) != set(type_ids):
        die("gamedata/entities.json and registries.json do not name the same entity types - run: mcgen.py gamedata")
    if (cubes := {name for name, t in types.items() if "AbstractCubeMob" in t["class"]}) != set(SMALLEST_CUBE):
        die(f"gen_attributes.SMALLEST_CUBE is not of every AbstractCubeMob, which are {sorted(cubes)}: read the setSize of the other")
    rows: list[dict[int, float]] = []
    row_of: dict[str, int] = {}
    supplier_of = [0xFF] * len(type_ids)
    for name in sorted(type_ids, key=lambda n: type_ids[n]):
        attrs = types[name].get("attributes")
        living = "LivingEntity" in types[name]["class"]
        if living != bool(attrs):
            die(f"{name}: {'a LivingEntity without' if living else 'not a LivingEntity, with'} attributes")
        if not attrs:
            continue
        if name in SMALLEST_CUBE:
            if not set(SMALLEST_CUBE[name]) <= set(attrs):
                die(f"gen_attributes.SMALLEST_CUBE: {name} has no such attributes any more")
            attrs = {**attrs, **SMALLEST_CUBE[name]}
        bases = {}
        for attr, base in attrs.items():
            if attr not in ids:
                die(f"{name}: its supplier names {attr}, which is no attribute")
            _, _, _, lo, hi, _ = info[ids[attr]]
            # What a fresh entity's attribute is worth is its base as it stands (kBase is read as the value too).
            if not isinstance(base, (int, float)) or not lo <= base <= hi:
                die(f"{name}: the base of {attr} is {base!r}, outside {lo}..{hi} - kBase would not be its value")
            bases[ids[attr]] = float(base)
        key = json.dumps(sorted(bases.items()))
        if key not in row_of:
            row_of[key] = len(rows)
            rows.append(bases)
        supplier_of[type_ids[name]] = row_of[key]
    if len(rows) >= 0xFF:
        die(f"{len(rows)} attribute suppliers: kSupplierOf holds a byte")

    o = [header, """
#include <string_view>

// Entity attributes (net.minecraft.world.entity.ai.attributes), from the game as it stands once it has
// loaded: the registry in its order - an attribute's id on the wire - and DefaultAttributes.
namespace proto::gen::attribute {

"""]
    for i, row in enumerate(info):
        o.append(f"inline constexpr unsigned {_ident(row[0])} = {i};\n")
    o.append(f"inline constexpr unsigned kCount = {len(info)};\n")
    o.append("""
struct Info {
    std::string_view name;         // "minecraft:gravity"
    std::string_view description;  // Attribute.descriptionId: the translation key of its name
    double def, min, max;          // RangedAttribute: getDefaultValue, and what sanitizeValue clamps to
    bool syncable;                 // Attribute.isClientSyncable
};

inline constexpr Info kInfo[kCount] = {
""")
    for name, description, default, lo, hi, syncable in info:
        o.append(f'    {{"{name}", "{description}", {_double(default)}, {_double(lo)}, {_double(hi)}, {str(syncable).lower()}}},\n')
    o.append("};\n\n// The attributes clients are told (bit = id).\n")
    o.append(f"inline constexpr unsigned long long kSyncable = 0x{sum(1 << i for i, e in enumerate(info) if e[5]):X}ull;\n")
    o.append("\n// The ids in the order of their names: find by binary search.\ninline constexpr unsigned char kByName[kCount] = {")
    o.append(", ".join(str(i) for i in sorted(range(len(info)), key=lambda i: info[i][0])))
    o.append("};\n")

    o.append("""
// AttributeModifier.Operation, by id (the wire's) with the name a tag spells it by.
inline constexpr unsigned kOperations = 3;
""")
    for op in ops:
        o.append(f"inline constexpr unsigned {'k' + ''.join(p.capitalize() for p in op['name'].split('_'))} = {op['id']};\n")
    o.append("inline constexpr std::string_view kOperationNames[kOperations] = {")
    o.append(", ".join(f'"{op["serialized"]}"' for op in ops))
    o.append("};\n")

    o.append(f"""
// DefaultAttributes.getSupplier: which attributes an entity type has, and the base of each - which is
// its value too, every one lying inside its attribute's range. One row for all the types that share it.
inline constexpr unsigned kSuppliers = {len(rows)};
inline constexpr unsigned char kNoSupplier = 0xFF;  // not a LivingEntity
inline constexpr unsigned char kSupplierOf[{len(supplier_of)}] = {{  // by entity type
""")
    for at in range(0, len(supplier_of), 20):
        o.append("    " + ", ".join(f"{s}" for s in supplier_of[at:at + 20]) + ",\n")
    o.append("};\ninline constexpr unsigned long long kHas[kSuppliers] = {\n")
    for bases in rows:
        o.append(f"    0x{sum(1 << i for i in bases):X}ull,\n")
    o.append("};\ninline constexpr double kBase[kSuppliers][kCount] = {\n")
    for bases in rows:
        o.append("    {" + ", ".join(_double(bases.get(i, 0.0)) for i in range(len(info))) + "},\n")
    o.append("};\n")

    o.append("""
// The modifiers the game's own code adds, each a static field of the class that adds it.
struct Modifier {
    std::string_view id;
    double amount;
    unsigned char operation;
    unsigned char attribute;  // the one its class puts it on
};
""")
    statics = game["statics"]
    for ident, cls, field, attr in MODIFIERS:
        m = statics.get(cls, {}).get(field)
        if not isinstance(m, dict) or set(m) != {"id", "amount", "operation"} or m["operation"] not in op_ids:
            die(f"gamedata/statics.json: {cls}.{field} is no attribute modifier any more - read the class")
        if f"minecraft:{attr}" not in ids:
            die(f"gen_attributes.MODIFIERS: {attr} is no attribute")
        o.append(f'inline constexpr Modifier {ident} = {{"{m["id"]}", {_double(m["amount"])}, {op_ids[m["operation"]]}, '
                 f'{ids["minecraft:" + attr]}}};  // {cls.rsplit(".", 1)[1]}.{field}\n')
    for ident, cls, field in MODIFIER_IDS:
        value = statics.get(cls, {}).get(field)
        if not isinstance(value, str):
            die(f"gamedata/statics.json: {cls}.{field} is no identifier any more - read the class")
        o.append(f'inline constexpr std::string_view {ident} = "{value}";  // {cls.rsplit(".", 1)[1]}.{field}\n')
    o.append("\n}  // namespace proto::gen::attribute\n")
    return "".join(o)
