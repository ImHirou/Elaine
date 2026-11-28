# SPDX-License-Identifier: GPL-3.0-or-later
"""The tables of a world's structures (src/worldgen/structure.cpp): worldgen_structures.hpp, and
worldgen_beard.hpp with worldgen_beard.bin.

Two sources, both vanilla's: the JSON under data/minecraft/worldgen/ in the jar - structure/ (what
a structure is), structure_set/ (where its starts are spread) - and structures.json of `mcgen.py
worldgen`, which says what no file says: the order of the registry (a structure's place among those
of its decoration step is what its random source is seeded with - structures of every dimension
count), the biomes a structure's tag comes to, and which sets a world of the overworld has, in the
order a chunk tries them.

Not every structure is ported. One src/worldgen has no code for is in the tables all the same -
its place in the order is another's seed - and is not `ported`: a world has it as vanilla has a
structure whose biomes a data pack emptied. It never starts; where it shares a set with others,
the draw that would have picked it picks again (ChunkGenerator.createStructures), exactly as on a
vanilla server with that pack - which is what tools/vanilla/structure_probe.py holds a world of
some structures to. The run stops at a type or a field that is new.
"""
from __future__ import annotations

import json
import struct

from mcgen import die, vdir

import worldgen

STEPS = ["raw_generation", "lakes", "local_modifications", "underground_structures", "surface_structures", "strongholds",
         "underground_ores", "underground_decoration", "fluid_springs", "vegetal_decoration", "top_layer_modification"]
# StructureType, in the order of its registry (BuiltInRegistries.STRUCTURE_TYPE), with the name of its Type.
TYPES = {
    "buried_treasure": "kBuriedTreasure", "desert_pyramid": "kDesertPyramid", "end_city": "kEndCity", "fortress": "kFortress",
    "igloo": "kIgloo", "jigsaw": "kJigsaw", "jungle_temple": "kJungleTemple", "mineshaft": "kMineshaft",
    "nether_fossil": "kNetherFossil", "ocean_monument": "kOceanMonument", "ocean_ruin": "kOceanRuin",
    "ruined_portal": "kRuinedPortal", "shipwreck": "kShipwreck", "stronghold": "kStronghold", "swamp_hut": "kSwampHut",
    "woodland_mansion": "kWoodlandMansion",
}
ADAPTATIONS = ["none", "bury", "beard_thin", "beard_box", "encapsulate"]  # TerrainAdjustment, in its order
REDUCTIONS = {"default": "kDefault", "legacy_type_1": "kLegacyType1", "legacy_type_2": "kLegacyType2", "legacy_type_3": "kLegacyType3"}
SPREADS = {"linear": "kLinear", "triangular": "kTriangular"}

# The structures src/worldgen makes, by name. Every other is in the tables and never starts.
PORTED_STRUCTURES: set[str] = set()


def strip(name: str) -> str:
    return name.removeprefix("minecraft:")


def cfloat(x: float) -> str:
    return struct.unpack("<f", struct.pack("<f", x))[0].hex() + "f"


def cstr(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


class StructureTables:
    def __init__(self, version: str, vanilla, possible: list[str]):
        self.vanilla = vanilla
        self.made = worldgen.load(version, "structures")
        self.biome_ids = {strip(name): i for i, name in enumerate(vanilla.entries("worldgen/biome"))}  # the registry as clients are sent it
        if len(self.biome_ids) > 128:
            die("gen_structures: more than 128 biomes: a structure's biomes are two words of bits")
        # BiomeSource.possibleBiomes: the biomes of the world. A structure with none of them never starts in it.
        self.possible = self.biomes(possible, "the overworld")
        self.structures = []   # (name, type, step, index in step, adaptation, ported, biome bits)
        self.index = {}
        in_step: dict[int, int] = {}
        for i, s in enumerate(self.made["structures"]):
            if s["type"] not in TYPES:
                die(f"gen_structures: {s['name']} is of the type {s['type']}: src/worldgen knows {sorted(TYPES)}")
            if s["terrain_adaptation"] not in ADAPTATIONS:
                die(f"gen_structures: {s['name']} has the terrain adaptation {s['terrain_adaptation']}: TerrainAdjustment had {ADAPTATIONS}")
            if not 0 <= s["step"] < len(STEPS):
                die(f"gen_structures: {s['name']} is of decoration step {s['step']}")
            place = in_step.get(s["step"], 0)
            in_step[s["step"]] = place + 1
            self.index[s["name"]] = i
            self.structures.append((s["name"], s["type"], s["step"], place, s["terrain_adaptation"], s["name"] in PORTED_STRUCTURES, self.biomes(s["biomes"], s["name"])))
        for name in PORTED_STRUCTURES:
            if name not in self.index:
                die(f"gen_structures: PORTED_STRUCTURES names {name}, which is no structure")
        self.sets, self.entries = [], []
        names = [s["name"] for s in self.made["sets"]]
        for s in self.made["sets"]:
            self.sets.append(self.set(s, names))

    def biomes(self, listed: list[str], what: str) -> int:
        bits = 0
        for name in listed:
            if strip(name) not in self.biome_ids:
                die(f"gen_structures: {what} names the biome {name}, which the registry does not have")
            bits |= 1 << self.biome_ids[strip(name)]
        return bits

    def set(self, made: dict, names: list[str]):
        """A structure set: StructureSet.CODEC, and its placement's (AbstractSpreadingStructurePlacement.placementCodec)."""
        path = f"data/minecraft/worldgen/structure_set/{made['name']}.json"
        if path not in self.vanilla.names:
            die(f"gen_structures: the game has a structure set {made['name']} that the jar has no file for")
        value = json.loads(self.vanilla.zip.read(path))
        if set(value) != {"placement", "structures"}:
            die(f"gen_structures: structure set {made['name']} has the fields {sorted(value)}")
        p = dict(value["placement"])
        kind = strip(p.pop("type"))
        salt = p.pop("salt", 0 if kind == "concentric_rings" else None)
        if salt is None or salt < 0:
            die(f"gen_structures: structure set {made['name']} has no salt")
        frequency = p.pop("frequency", 1.0)
        reduction = strip(p.pop("frequency_reduction_method", "default"))
        if reduction not in REDUCTIONS:
            die(f"gen_structures: structure set {made['name']} thins its starts out by {reduction}: src/worldgen knows {sorted(REDUCTIONS)}")
        locate = p.pop("locate_offset", [0, 0, 0])
        zone = p.pop("exclusion_zone", None)
        exclusion_set, exclusion_chunks = -1, 0
        if zone is not None:
            if set(zone) != {"other_set", "chunk_count"} or strip(zone["other_set"]) not in names:
                die(f"gen_structures: structure set {made['name']} keeps away from {zone}: no set of this world")
            exclusion_set, exclusion_chunks = names.index(strip(zone["other_set"])), zone["chunk_count"]
        spacing = separation = count = 0
        spread, preferred, rings = "linear", 0, False
        if kind == "random_spread":
            spacing, separation = p.pop("spacing"), p.pop("separation")
            spread = strip(p.pop("spread_type", "linear"))
            if spread not in SPREADS:
                die(f"gen_structures: structure set {made['name']} is spread {spread}: RandomSpreadType had {sorted(SPREADS)}")
            if spacing <= separation:
                die(f"gen_structures: structure set {made['name']}: spacing {spacing}, separation {separation}")
        elif kind == "concentric_rings":
            rings = True
            spacing, separation, count = p.pop("distance"), p.pop("spread"), p.pop("count")  # (distance and spread, where a spread set has its two)
            p.pop("preferred_biomes")
            preferred = self.biomes(made.get("preferred_biomes", []), made["name"])
        else:
            die(f"gen_structures: structure set {made['name']} is placed by {kind}: src/worldgen knows random_spread and concentric_rings")
        if p:
            die(f"gen_structures: the placement of structure set {made['name']} has fields src/worldgen does not read: {sorted(p)}")
        first = len(self.entries)
        listed = [(strip(e["structure"]), e["weight"]) for e in value["structures"]]
        # A chunk asks every structure it tries about the climate through one sampler, whose caches
        # answer by what they were asked before: a structure that is left out of a set would leave its
        # questions out, and the next one tried would be told otherwise than in vanilla. A set whose
        # structures are all left out is not tried at all, there as here.
        ported = [name for name, _ in listed if name in PORTED_STRUCTURES]
        if ported and len(ported) != len(listed):
            die(f"gen_structures: structure set {made['name']} is ported in part ({', '.join(ported)}): a set is ported whole")
        if listed != [(e["structure"], e["weight"]) for e in made["structures"]]:
            die(f"gen_structures: structure set {made['name']} is not what its file says")
        for name, weight in listed:
            if weight <= 0:
                die(f"gen_structures: structure set {made['name']} gives {name} the weight {weight}")
            self.entries.append((self.index[name], weight))
        return (made["name"], rings, spacing, separation, spread, salt, frequency, reduction, exclusion_set, exclusion_chunks, locate, count,
                preferred, first, len(listed))


def emit(hdr: str, version: str, vanilla, possible: list[str]) -> dict:
    t = StructureTables(version, vanilla, possible)
    beard = vdir(version) / "worldgen" / "beard.bin"
    if not beard.exists() or beard.stat().st_size != 24 * 24 * 24 * 4:
        die("gen_structures: worldgen/beard.bin is missing or not Beardifier's kernel of 24 x 24 x 24 floats - run: mcgen.py worldgen")
    words = lambda bits: f"{{0x{bits & (1 << 64) - 1:016x}ull, 0x{bits >> 64:016x}ull}}"
    out = [hdr, f"""
// A world's structures: what there is, in the order of vanilla's registry, and how the starts of
// each set are spread. Made of the jar's data/minecraft/worldgen/{{structure,structure_set}}/ and
// of structures.json (mcgen.py worldgen): tools/mcgen/gen_structures.py. Included by
// src/worldgen/structure.cpp only.

#include <string_view>

#include "base/types.hpp"

namespace proto::gen::worldgen::structure {{

enum class Type : u8 {{ {", ".join(TYPES.values())} }};  // StructureType
enum class Adaptation : u8 {{ kNone, kBury, kBeardThin, kBeardBox, kEncapsulate }};  // TerrainAdjustment

struct Structure {{
    std::string_view name;
    Type type;
    u8 step;   // GenerationStep.Decoration
    u8 index;  // its place among the structures of its step, of every dimension: what its random source is seeded with
    Adaptation adaptation;
    bool ported;    // src/worldgen makes it; one that is not never starts
    u64 biomes[2];  // where it may start: a bit a biome, by the id clients are sent
}};

// BiomeSource.possibleBiomes: the biomes of the overworld.
inline constexpr u64 kPossibleBiomes[2] = {words(t.possible)};

inline constexpr u32 kStructureCount = {len(t.structures)};
inline constexpr Structure kStructures[kStructureCount] = {{
"""]
    for name, kind, step, place, adaptation, ported, biomes in t.structures:
        out.append(f"    {{{cstr(name)}, Type::{TYPES[kind]}, {step}, {place}, Adaptation::{['kNone', 'kBury', 'kBeardThin', 'kBeardBox', 'kEncapsulate'][ADAPTATIONS.index(adaptation)]}, "
                   f"{'true' if ported else 'false'}, {words(biomes)}}},\n")
    out.append("};\n\nnamespace id {\n")
    for i, (name, *_) in enumerate(t.structures):
        out.append(f"inline constexpr u32 k{''.join(part.capitalize() for part in name.split('_'))} = {i};\n")
    out.append(f"""}}  // namespace id

// The structures of each decoration step, in the order a decoration places them.
inline constexpr u8 kStepFirst[{len(STEPS) + 1}] = {{""")
    by_step = [[i for i, s in enumerate(t.structures) if s[2] == step] for step in range(len(STEPS))]
    first = 0
    for of in by_step:
        out.append(f"{first}, ")
        first += len(of)
    out.append(f"{first}}};\ninline constexpr u8 kStepStructures[{first}] = {{{', '.join(str(i) for of in by_step for i in of)}}};\n")
    out.append(f"""
// A structure set (StructureSet): the structures one start is drawn from, and where the starts
// are. Spread at random (RandomSpreadStructurePlacement): one chunk in every square of `spacing`
// chunks, `separation` from the square's far edges at least. Or in rings around the origin
// (ConcentricRingsStructurePlacement): `spacing` is its distance, `separation` its spread.
enum class Spread : u8 {{ kLinear, kTriangular }};  // RandomSpreadType
enum class Reduction : u8 {{ kDefault, kLegacyType1, kLegacyType2, kLegacyType3 }};  // FrequencyReductionMethod
struct Entry {{
    u16 structure, weight;
}};
struct Set {{
    std::string_view name;
    bool rings;
    i32 spacing, separation;
    Spread spread;
    i32 salt;
    float frequency;  // 1: every chunk the spread picks; less: thinned out by `reduction`
    Reduction reduction;
    i16 exclusion_set;  // not within `exclusion_chunks` of a chunk the spread of that set picks; -1: no such set
    i32 exclusion_chunks;
    i32 locate[3];  // StructurePlacement.locateOffset
    i32 count;      // rings: how many
    u64 preferred[2];  // rings: the biomes a start moves to if one is near
    u16 first, entries;  // kEntries
}};

// The sets of a world of the overworld, in the order a chunk tries them (ChunkGeneratorStructureState.possibleStructureSets).
inline constexpr u32 kSetCount = {len(t.sets)};
inline constexpr Set kSets[kSetCount] = {{
""")
    for name, rings, spacing, separation, spread, salt, frequency, reduction, zone, zone_chunks, locate, count, preferred, first, n in t.sets:
        out.append(f"    {{{cstr(name)}, {'true' if rings else 'false'}, {spacing}, {separation}, Spread::{SPREADS[spread]}, {salt}, {cfloat(frequency)}, "
                   f"Reduction::{REDUCTIONS[reduction]}, {zone}, {zone_chunks}, {{{locate[0]}, {locate[1]}, {locate[2]}}}, {count}, {words(preferred)}, {first}, {n}}},\n")
    out.append(f"}};\ninline constexpr Entry kEntries[{len(t.entries)}] = {{\n")
    for structure, weight in t.entries:
        out.append(f"    {{{structure}, {weight}}},  // {t.structures[structure][0]}\n")
    out.append("""};

}  // namespace proto::gen::worldgen::structure
""")
    kernel = hdr + """
// Beardifier.BEARD_KERNEL: 24 x 24 x 24 floats, by (z * 24 + x) * 24 + y - as the JVM's Math.pow
// made them (mcgen.py worldgen). Included by src/worldgen/beard.cpp only.

namespace proto::gen::worldgen::structure {

alignas(4) inline constexpr unsigned char kBeardKernel[] = {
#embed "worldgen_beard.bin"
};

}  // namespace proto::gen::worldgen::structure
"""
    (vdir(version) / "worldgen" / "ported_structures.txt").write_text("".join(f"{name}\n" for name in sorted(PORTED_STRUCTURES)))
    return {"worldgen_structures.hpp": "".join(out), "worldgen_beard.hpp": kernel, "worldgen_beard.bin": beard.read_bytes(),
            "_stats": {"structures": len(t.structures), "structures_ported": len(PORTED_STRUCTURES), "structure_sets": len(t.sets)}}
