# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the attributes of a place, and what a biome says of those the game asks -> biomes.hpp.

  environment::kAttributes   minecraft:environment_attribute, by its numbers: what a value of each is, between which ends it has to lie,
                             whether a client is told of it, and whether a biome may say anything of it (EnvironmentAttributes)
  environment::kSays         by biome: what it makes of the attributes that are a yes or a no and that the game asks by place

(What spawns in a biome are two of them as well: gen_spawning.py. What a timeline or a dimension type says of one stands with whoever
asks it.)"""

from __future__ import annotations

import json
import re

import mcgen
import pseudo
from mcgen import die

ATTRIBUTES = "net.minecraft.world.attribute.EnvironmentAttributes"
KINDS = ["BOOLEAN", "TRI_STATE", "FLOAT", "ANGLE_DEGREES", "RGB_COLOR", "ARGB_COLOR", "INTEGER", "MOON_PHASE", "ACTIVITY", "BED_RULE",
         "PARTICLE", "AMBIENT_PARTICLES", "BACKGROUND_MUSIC", "AMBIENT_SOUNDS", "MOB_SPAWN_SETTINGS"]
# AttributeRange: UNIT_FLOAT, UNIT_FLOAT_EPSILON, NON_NEGATIVE_FLOAT (its end is infinity: no float is beyond the greatest)
RANGES = {"UNIT_FLOAT": ("0.0f", "1.0f"), "UNIT_FLOAT_EPSILON": ("0.0f", "0.9999999f"), "NON_NEGATIVE_FLOAT": ("0.0f", "FLT_MAX")}
# What the game asks of a biome, a yes or a no: its place in kSays. Who has another asked by place enters it here, at the end.
ASKED = ["gameplay/increased_fire_burnout", "gameplay/snow_golem_melts", "gameplay/can_pillager_patrol_spawn"]


def camel(name: str) -> str:
    return "k" + "".join(part.capitalize() for part in re.split(r"[/_]", name))


# EnvironmentAttribute.defaultValue, as javac has it, of what is not a number: what a word of its has as `whole` (attributes.hpp). A particle, a
# music, sounds, what spawns: nought - those four stand in server/packs/environment.cpp (default_value), which this holds to these names.
DEFAULTS = {
    "TRI_STATE": {"TriState.DEFAULT": 2}, "MOON_PHASE": {"MoonPhase.FULL_MOON": 0}, "ACTIVITY": {"Activity.IDLE": 1},
    # BedRule: can_sleep | can_set_spawn << 2 | 32 (destroy_on_leave) | 64 (error_message): gen_game's bed_rule
    "BED_RULE": {"BedRule.CAN_SLEEP_WHEN_DARK": 1 | 0 << 2 | 64, "BedRule.DESTROY_ON_LEAVE": 1 | 2 << 2 | 32 | 64},
    "PARTICLE": {"ParticleTypes.DRIPPING_DRIPSTONE_WATER": 0}, "AMBIENT_PARTICLES": {"List.of()": 0}, "BACKGROUND_MUSIC": {"BackgroundMusic.EMPTY": 0},
    "AMBIENT_SOUNDS": {"AmbientSounds.EMPTY": 0}, "MOB_SPAWN_SETTINGS": {"MobSpawnSettings.EMPTY": 0}}


def default_of(name: str, kind: str, said: str) -> tuple[str, str]:
    """(number, whole)"""
    if kind in ("FLOAT", "ANGLE_DEGREES") and (m := re.fullmatch(r"Float\.valueOf\((-?[\d.]+)f?\)", said)):
        return f"{float(m.group(1))}f", "0"
    if kind == "BOOLEAN" and (m := re.fullmatch(r"Boolean\.valueOf\(([01])\)", said)):
        return "0.0f", m.group(1)
    if kind in ("RGB_COLOR", "ARGB_COLOR") and (m := re.fullmatch(r"ARGB\.vector(?:3fFromRGB24|4fFromARGB32)\((-?\d+)\)", said)):
        return "0.0f", m.group(1)
    if said not in DEFAULTS.get(kind, {}):
        die(f"gen_biomes: {name} is {said} where nobody says anything of it: enter it in DEFAULTS")
    return "0.0f", str(DEFAULTS[kind][said])


def attributes(version: str, static_regs: dict) -> list[tuple]:
    """(name, kind, least, most, told, positional, number, whole) of each, in the order of the registry; the last two are its default."""
    text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [ATTRIBUTES]), None, fields=False)
    found = {}
    for line in text.splitlines():
        m = re.match(r'\s*\w+ = register\("([a-z_/]+)", EnvironmentAttribute\.builder\(AttributeTypes\.(\w+)\)\.defaultValue\((.*)\);$', line)
        if not m:
            if "= register(" in line:
                die(f"gen_biomes: an environment attribute registered in a way that is not read: {line.strip()[:200]}")
            continue
        name, kind, rest = m.groups()
        # (Behind the default, which may be anything: the calls that end the builder's chain.)
        tail = re.search(r"((?:\.(?:valueRange\([\w., ()]*\)|spatiallyInterpolated\(\)|syncable\(\)|notPositional\(\)|fullResolutionBiomes\(\)))*)$",
                         rest).group(1)
        least, most = "-FLT_MAX", "FLT_MAX"
        if r := re.search(r"\.valueRange\(AttributeRange\.(\w+)(?:\(([^)]*)\))?\)", tail):
            if r.group(1) in RANGES:
                least, most = RANGES[r.group(1)]
            elif r.group(1) == "ofFloat" and (ends := re.fullmatch(r"([\d.]+)f?, ([\d.]+)f?", r.group(2) or "")):
                least, most = (f"{float(end)}f" for end in ends.groups())
            else:
                die(f"gen_biomes: {name} has a range that is not read: {tail}")
        elif "valueRange" in line:
            die(f"gen_biomes: {name} has a range where none is looked for: {line.strip()[:200]}")
        if kind not in KINDS:
            die(f"gen_biomes: {name} is of the type {kind}: server/packs/attributes.cpp has no word for it")
        found[f"minecraft:{name}"] = (name, kind, least, most, ".syncable()" in tail, ".notPositional()" not in tail,
                                      *default_of(name, kind, rest[:len(rest) - len(tail)].removesuffix(")")))
        if (".syncable()" in line) != (".syncable()" in tail) or ("notPositional" in line) != (".notPositional()" in tail):
            die(f"gen_biomes: {name}: {line.strip()[:200]}")
    entries = static_regs["minecraft:environment_attribute"]["entries"]
    if set(entries) != set(found):
        die(f"gen_biomes: the registry and EnvironmentAttributes do not have the same: {sorted(set(entries) ^ set(found))[:4]}")
    return [found[name] for name, _ in sorted(entries.items(), key=lambda kv: kv[1]["protocol_id"])]


def emit(hdr: str, version: str, static_regs: dict, data) -> str:
    rows = attributes(version, static_regs)
    kinds = {name: kind for name, kind, *_ in rows}
    if any(kinds.get(name) != "BOOLEAN" for name in ASKED):
        die(f"gen_biomes: one of {ASKED} is no yes or no")
    biomes = data.entries("worldgen/biome")
    says = []
    for biome in biomes:
        its = json.loads(data.zip.read(f"data/minecraft/worldgen/biome/{biome.split(':', 1)[1]}.json")).get("attributes", {})
        bits = 0
        for at, name in enumerate(ASKED):
            value = its.get("minecraft:" + name)
            if value is not None and not isinstance(value, bool):
                die(f"gen_biomes: {biome} says {value!r} of {name}: no jar had a modifier there")
            bits |= (0b10 if value is None else 0b11 if value else 0) << (2 * at)
        says.append(bits)
    o = [hdr, """
// The attributes of a place, and what a biome says of them (tools/mcgen/gen_biomes.py).
#include <cfloat>
#include <string_view>

namespace proto::gen::environment {

// AttributeTypes: what a value is.
enum class Kind : unsigned char {
"""]
    o += [f"    {camel(kind.lower())},\n" for kind in KINDS]
    o.append("""};
// minecraft:environment_attribute: EnvironmentAttributes, by the registry's numbers.
struct Attribute {
    std::string_view name;
    Kind kind;
    bool told;         // isSyncable: a client is told what a biome or a dimension type says of it
    bool positional;   // isPositional: a biome may say something of it
    float least, most; // AttributeRange, of a number
    float number;      // its defaultValue: of a number, and of what else is one word (AttributeWord::whole; a colour as 0xaarrggbb)
    int whole;
};
""")
    o.append(f"inline constexpr Attribute kAttributes[{len(rows)}] = {{\n")
    flag = lambda v: "true" if v else "false"
    o += [f'    {{"minecraft:{name}", Kind::{camel(kind.lower())}, {flag(told)}, {flag(positional)}, {least}, {most}, {number}, {whole}}},\n'
          for name, kind, least, most, told, positional, number, whole in rows]
    o.append("};\nnamespace attribute {\n")
    o += [f"inline constexpr unsigned {camel(row[0])} = {i};\n" for i, row in enumerate(rows)]
    o.append("""}  // namespace attribute

// What a biome makes of those that are a yes or a no and that the game asks by place (EnvironmentAttributeMap.applyModifier): two bits
// each, what comes of a no - of the dimension's own word - and what of a yes. One that says nothing leaves it as it is.
""")
    o.append(f"inline constexpr unsigned kAsked[{len(ASKED)}] = {{{', '.join(f'attribute::{camel(name)}' for name in ASKED)}}};\n")
    o += [f"inline constexpr unsigned kAsks{camel(name.split('/')[1])[1:]} = {at};\n" for at, name in enumerate(ASKED)]
    o.append(f"inline constexpr unsigned kSaysNothing = 0x{sum(2 << 2 * at for at in range(16)):x};\n")
    o.append(f"inline constexpr unsigned kSays[{len(says)}] = {{\n")
    over = sum(2 << 2 * at for at in range(len(ASKED), 16))
    o += [f"    0x{bits | over:x},  // {biome}\n" for bits, biome in zip(says, biomes)]
    o.append("""};
// ...of one of them: `asks` is a place in kAsked, `otherwise` what holds where a biome says nothing.
inline bool says(unsigned biome, unsigned asks, bool otherwise) {
    return biome < kSays.size() ? (kSays[biome] >> (2 * asks + otherwise) & 1) != 0 : otherwise;
}

}  // namespace proto::gen::environment
""")
    return "".join(o)
