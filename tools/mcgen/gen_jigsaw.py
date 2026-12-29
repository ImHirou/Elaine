# SPDX-License-Identifier: GPL-3.0-or-later
"""The tables of jigsaw structures (src/worldgen/jigsaw.cpp): worldgen_jigsaw.hpp with worldgen_jigsaw.bin.

A jigsaw structure is assembled of the elements of template pools: a start pool, and from every
jigsaw block of a piece that was placed the pool that block names. Three sources, all vanilla's:
the structures' and the pools' files in the jar (data/minecraft/worldgen/structure/,
template_pool/); the templates as the game holds them (gen_templates.TemplateBlob - a jigsaw block's
tag as StructureTemplate.JigsawBlockInfo reads it); and pools.bin of `mcgen.py worldgen`, which has
of every pool's every element the tag a piece saves it as (PoolElementStructurePiece, "pool_element").

Only what the ported structures can come to is in the tables: their start pools, and whatever pool
a jigsaw of a template of those names, and its fallback - and so on. The processors of an element
become rows of gen_features.py's tables like every other list of processors, its templates rows of
the blob, a feature it places a placed feature: this module is run from within gen_features.emit,
before those tables are written. A type or a field that is new stops the run.
"""
from __future__ import annotations

import json
import struct

from mcgen import die, vdir

import worldgen

ELEMENT_TYPES = {"empty_pool_element": "kEmpty", "single_pool_element": "kSingle", "legacy_single_pool_element": "kLegacySingle",
                 "feature_pool_element": "kFeature", "list_pool_element": "kList"}
HEIGHTMAPS = {"WORLD_SURFACE_WG": "kWorldSurfaceWg", "OCEAN_FLOOR_WG": "kOceanFloorWg"}   # proto::gen::worldgen: a heightmap's bit
ORIENTATIONS = ["down_east", "down_north", "down_south", "down_west", "up_east", "up_north", "up_south", "up_west",
                "west_up", "east_up", "north_up", "south_up"]   # FrontAndTop, in its order
DIRECTIONS = ["down", "up", "north", "south", "west", "east"]


def strip(name: str) -> str:
    return name.removeprefix("minecraft:")


def cstr(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def read_pool_tags(version: str) -> dict[str, list[tuple[int, bytes]]]:
    """pools.bin: per pool, of every element its weight and the entries of its saved tag."""
    path = vdir(version) / "worldgen" / "pools.bin"
    if not path.exists():
        die("gen_jigsaw: worldgen/pools.bin is missing - run: mcgen.py worldgen")
    data = path.read_bytes()
    if data[:8] != b"WGPOOL01":
        die("gen_jigsaw: worldgen/pools.bin is not this generator's - run: mcgen.py worldgen")
    at = 8

    def i32() -> int:
        nonlocal at
        at += 4
        return struct.unpack_from("<i", data, at - 4)[0]

    out = {}
    for _ in range(i32()):
        n = i32()
        name = data[at:at + n].decode()
        at += n
        elements = []
        for _ in range(i32()):
            weight, size = i32(), i32()
            elements.append((weight, data[at:at + size]))
            at += size
        out[name] = elements
    return out


class JigsawTables:
    def __init__(self, t, version: str, vanilla, structures: list[str]):
        """`t`: gen_features.FeatureTables, which takes the templates, the processors and the features in."""
        self.t, self.vanilla = t, vanilla
        self.tags = read_pool_tags(version)
        self.elements: list = []        # (type, rigid, liquid, a, children, processors first, count, tag at, tag len, what)
        self.element_of: dict = {}
        self.children: list[int] = []
        self.held = bytearray()         # the saved tags
        self.pools: list = []           # (name, fallback, [element per unit of weight])
        self.pool_of: dict[str, int] = {}
        self.structures: list = []      # (name, row)
        self.alias_rows: list = []      # (kind, alias, first, count, total): PoolAliasBinding
        self.alias_groups: list = []    # the bindings of a random group's groups, one group after the other
        self.alias_entries: list = []   # (a, n, weight): of a random alias a target pool; of a random group its bindings in alias_groups
        open_pools: list[str] = []

        def want(pool: str) -> None:
            pool = pool if ":" in pool else "minecraft:" + pool
            if pool not in self.pool_of and pool not in open_pools:
                open_pools.append(pool)

        for name in structures:
            value = json.loads(vanilla.zip.read(f"data/minecraft/worldgen/structure/{name}.json"))
            own = {k: v for k, v in value.items() if k not in ("type", "biomes", "spawn_overrides", "step", "terrain_adaptation")}
            known = {"start_pool", "size", "start_height", "use_expansion_hack", "max_distance_from_center", "project_start_to_heightmap",
                     "start_jigsaw_name", "dimension_padding", "liquid_settings", "pool_aliases"}
            if not set(own) <= known:
                die(f"gen_jigsaw: {name} has the fields {sorted(set(own) - known)}: src/worldgen/jigsaw.cpp has no word for them")
            height = own["start_height"]
            if set(height) == {"absolute"}:
                low = high = height["absolute"]
            elif height.get("type") == "minecraft:uniform" and set(height["min_inclusive"]) == {"absolute"} and set(height["max_inclusive"]) == {"absolute"}:
                low, high = height["min_inclusive"]["absolute"], height["max_inclusive"]["absolute"]
                if low >= high:
                    die(f"gen_jigsaw: {name} starts at a height from {low} to {high}")
            else:
                die(f"gen_jigsaw: {name} starts at the height {height}: src/worldgen/jigsaw.cpp knows a number and a range of numbers")
            far = own["max_distance_from_center"]
            horizontal, vertical = (far, far) if isinstance(far, int) else (far["horizontal"], far.get("vertical", 4064))   # (DimensionType.Y_SIZE)
            pad = own.get("dimension_padding", 0)
            bottom, top = (pad, pad) if isinstance(pad, int) else (pad.get("bottom", 0), pad.get("top", 0))
            heightmap = own.get("project_start_to_heightmap")
            if heightmap is not None and heightmap not in HEIGHTMAPS:
                die(f"gen_jigsaw: {name} is projected to the heightmap {heightmap}")
            liquid = own.get("liquid_settings", "apply_waterlogging")
            if liquid not in ("apply_waterlogging", "ignore_waterlogging"):
                die(f"gen_jigsaw: {name} has the liquid settings {liquid}")
            want(own["start_pool"])
            first_alias = len(self.alias_rows)
            top_level = [self.alias(binding, name, want) for binding in own.get("pool_aliases", [])]
            self.alias_rows += top_level
            for row in top_level:
                if row[1] == own["start_pool"]:
                    die(f"gen_jigsaw: {name} has an alias for its own start pool: src/worldgen/jigsaw.cpp looks none up for that")
            self.structures.append((name, own["start_pool"], own.get("start_jigsaw_name"), int(own["size"]), low, high, bool(own["use_expansion_hack"]),
                                    heightmap, horizontal, vertical, bottom, top, liquid == "apply_waterlogging", first_alias, len(top_level)))
        self.follow(open_pools, want)

    def rest(self) -> None:
        """The pools no structure comes to, behind those: `/place jigsaw` begins with any."""
        open_pools: list[str] = []

        def want(pool: str) -> None:
            pool = pool if ":" in pool else "minecraft:" + pool
            if pool not in self.pool_of and pool not in open_pools:
                open_pools.append(pool)

        folder = "data/minecraft/worldgen/template_pool/"
        for path in sorted(self.vanilla.names):
            if path.startswith(folder) and path.endswith(".json"):
                want("minecraft:" + path[len(folder):-len(".json")])
        self.follow(open_pools, want)

    def follow(self, open_pools: list[str], want) -> None:
        """The pools that can be come to, in the order they are found: a pool, what its templates' jigsaws name, its fallback."""
        vanilla = self.vanilla
        while open_pools:
            name = open_pools.pop(0)
            path = f"data/minecraft/worldgen/template_pool/{strip(name)}.json"
            if path not in vanilla.names:
                continue   # (a jigsaw that names a pool there is none of finds none: JigsawPlacement goes on to the next)
            value = json.loads(vanilla.zip.read(path))
            if set(value) != {"elements", "fallback"}:
                die(f"gen_jigsaw: the pool {name} has the fields {sorted(value)}")
            saved = self.tags.get(name)
            if saved is None or [w for w, _ in saved] != [e["weight"] for e in value["elements"]]:
                die(f"gen_jigsaw: worldgen/pools.bin does not have the pool {name} as its file has it - run: mcgen.py worldgen")
            self.pool_of[name] = len(self.pools)
            by_weight = []
            for entry, (weight, tag) in zip(value["elements"], saved):
                by_weight += [self.element(entry["element"], tag, name, want)] * weight
            self.pools.append((name, value["fallback"], by_weight))
            want(value["fallback"])

    def alias(self, value: dict, where: str, want) -> tuple:
        """A PoolAliasBinding: (kind, the pool's name it stands for, first, count, total weight). The pools it can name are wanted."""
        kind = strip(value.get("type", ""))
        full = lambda pool: pool if ":" in pool else "minecraft:" + pool
        if kind == "direct" and set(value) == {"type", "alias", "target"}:
            want(value["target"])
            return ("kDirect", full(value["alias"]), full(value["target"]), 0, 0)
        if kind == "random" and set(value) == {"type", "alias", "targets"}:
            first = len(self.alias_entries)
            for entry in value["targets"]:
                want(entry["data"])
                self.alias_entries.append((full(entry["data"]), 0, int(entry["weight"])))
            return ("kRandom", full(value["alias"]), first, len(value["targets"]), sum(int(e["weight"]) for e in value["targets"]))
        if kind == "random_group" and set(value) == {"type", "groups"}:
            groups = []
            for group in value["groups"]:
                rows = [self.alias(binding, where, want) for binding in group["data"]]
                if any(row[0] == "kRandomGroup" for row in rows):
                    die(f"gen_jigsaw: {where} has a group of aliases within a group")
                groups.append((len(self.alias_groups), len(rows), int(group["weight"])))
                self.alias_groups += rows
            first = len(self.alias_entries)
            self.alias_entries += groups
            return ("kRandomGroup", "", first, len(groups), sum(weight for _, _, weight in groups))
        die(f"gen_jigsaw: {where} has an alias of pools written as {value}")

    def element(self, value: dict, tag: bytes | None, where: str, want) -> int:
        kind = strip(value.get("element_type", ""))
        if kind not in ELEMENT_TYPES:
            die(f"gen_jigsaw: an element of {where} is of the type {kind}")
        t = self.t
        rigid = value.get("projection", "rigid") == "rigid"
        if value.get("projection", "rigid") not in ("rigid", "terrain_matching"):
            die(f"gen_jigsaw: an element of {where} is projected {value['projection']}")
        liquid, a, children, processors = 0, 0, [], (0, 0)
        if kind in ("single_pool_element", "legacy_single_pool_element"):
            if not set(value) <= {"element_type", "location", "processors", "projection", "override_liquid_settings"}:
                die(f"gen_jigsaw: an element of {where} written as {sorted(value)}")
            liquid = {None: 0, "apply_waterlogging": 1, "ignore_waterlogging": 2}[value.get("override_liquid_settings")]
            location = value["location"] if ":" in value["location"] else "minecraft:" + value["location"]
            made = t.blob.all.get(location)
            if made is None:
                # The game has a pool that names a template there is none of. StructureTemplateManager.getOrCreate hands
                # out an empty template for it - no blocks, no jigsaws, a size of nothing - and so does the blob.
                made = t.blob.all[location] = {"size": (0, 0, 0), "tags": [], "palettes": [], "entities": []}
            if len(made["palettes"]) > 1:
                die(f"gen_jigsaw: {location} is a piece of a jigsaw and has {len(made['palettes'])} palettes: its jigsaws would be drawn with one")
            a = t.template(location)
            processors = t.processor_list(value["processors"])
            for jigsaw in made["tags"]:
                if jigsaw["kind"] == 2:
                    want(jigsaw["pool"])
        elif kind == "feature_pool_element":
            if set(value) != {"element_type", "feature", "projection"}:
                die(f"gen_jigsaw: an element of {where} written as {sorted(value)}")
            a = t.placed_ref(value["feature"])
        elif kind == "list_pool_element":
            if set(value) != {"element_type", "elements", "projection"} or not value["elements"]:
                die(f"gen_jigsaw: an element of {where} written as {sorted(value)}")
            # (ListPoolElement.setProjection: its elements are projected as the list is.)
            children = [self.element({**child, "projection": value["projection"]}, None, where, want) for child in value["elements"]]
        key = (kind, rigid, liquid, a, tuple(children), processors, tag)
        if key not in self.element_of:
            first_child = len(self.children)
            self.children += children
            at = len(self.held)
            self.held += tag or b""
            self.element_of[key] = len(self.elements)
            self.elements.append((ELEMENT_TYPES[kind], rigid, liquid, a, first_child, len(children), processors[0], processors[1], at, len(tag or b""),
                                  value.get("location") or value.get("feature") or kind))
        return self.element_of[key]

    def size_y(self, element: int) -> int:
        """StructurePoolElement.getBoundingBox(manager, ZERO, NONE).getYSpan(); 0 for the element that has no box."""
        kind, _, _, a, first, count, *_ = self.elements[element]
        if kind == "kEmpty":
            return 0
        if kind in ("kSingle", "kLegacySingle"):
            name = next(n for n, i in self.t.blob.ids.items() if i == a)
            return abs(self.t.blob.all[name]["size"][1] - 1) + 1   # (a template of no size has a box from -1 to 0)
        if kind == "kFeature":
            return 1
        return max(self.size_y(child) for child in self.children[first:first + count])

    def emit(self, hdr: str, names: dict[str, int]) -> dict:
        """`names`: the words of the template tables (tpl::kNames), by what they say."""
        def said(name: str) -> int:
            if name not in names:
                die(f"gen_jigsaw: {name} is a name that no jigsaw of a template says: src/worldgen/jigsaw.cpp looks its letters up")
            return names[name]

        t = self.t
        if len(self.elements) > 65535 or len(self.pools) > 65535:
            die("gen_jigsaw: more elements or pools than 16 bits count")
        orientation = t.blocks.blocks["minecraft:jigsaw"]["properties"].get("orientation")
        if orientation != ORIENTATIONS:
            die("gen_jigsaw: a jigsaw's orientations are not FrontAndTop's twelve in their order")
        out = [hdr, f"""
// Jigsaw structures (tools/mcgen/gen_jigsaw.py): the pools their pieces are drawn from, what an
// element of a pool is, and what each structure's file says. Made of the jar's
// data/minecraft/worldgen/{{structure,template_pool}}/ and of pools.bin (mcgen.py worldgen), for the
// structures src/worldgen makes. Included by src/worldgen/jigsaw.cpp only.

#include <string_view>

#include "base/types.hpp"

namespace proto::gen::worldgen::jigsaw {{

// A StructurePoolElement. kSingle, kLegacySingle: a template (tpl::kTemplates[a]) with its list of
// processors (feature::kProcessors) - a legacy one leaves the template's air out. kFeature: a placed
// feature (feature::kPlaced[a]). kList: kChildren[a .. a + children), placed one over the other.
// `rigid`: StructureTemplatePool.Projection - or it lies on the ground, block by block. `liquid`: 0 as
// its structure says, 1 water stays in what is put into it, 2 it does not. kTagBytes[tag .. tag + len):
// the element as a piece saves it (the entries of "pool_element"). kCornerChecks[checks .. checks +
// check_count): its CornerConstraint. (None of the jar's has one.)
enum class ElementType : u8 {{ kEmpty, kSingle, kLegacySingle, kFeature, kList }};
struct Element {{
    ElementType type;
    bool rigid;
    u8 liquid;
    u16 a, children;
    u16 processors, processor_count;
    u32 tag, tag_len;
    u32 checks = 0;
    u8 check_count = 0;
}};
// CornerConstraint.DensityPredicate: of so many of the corners of a piece's box, `padding` blocks wider on
// every side, a density function has to lie from `least` to `most`: of `fewest` at the fewest, and no more than
// `most_corners`. `function`: its place among those that such a check asks (kCornerNodes, worldgen.hpp).
enum class Corners : u8 {{ kTop, kBottom, kAll }};
struct CornerCheck {{
    double least, most;
    u16 function;
    Corners corners;
    u8 padding, fewest, most_corners;
}};
inline constexpr CornerCheck kCornerChecks[1] = {{}};
// A StructureTemplatePool: kPoolElements[first .. first + count) - each element as often as its
// weight says, in the order of the file - the pool that is drawn from when none of them fits, and
// the tallest of its elements (getMaxSize).
struct Pool {{
    std::string_view name;
    u16 fallback;  // 0xFFFF: a pool there is none of
    u32 first, count;
    i32 max_size;
}};
// A JigsawStructure. start_jigsaw: tpl::kNames, or 0xFFFF for none.
// heightmap: the bit of the one its start is projected to, 0 for none.
// `height`, where it is not 0: feature::kHeights[height - 1] says how high it starts, and not start_low, start_high.
struct Structure {{
    u16 start_pool;
    u16 start_jigsaw;
    i32 max_depth;
    i32 start_low, start_high;  // HeightProvider: one height, or any from the one to the other
    bool expansion_hack;
    u8 heightmap;
    i32 max_horizontal, max_vertical;  // JigsawStructure.MaxDistance
    i32 pad_bottom, pad_top;           // DimensionPadding
    bool waterlog;                     // LiquidSettings.APPLY_WATERLOGGING
    u16 aliases, alias_count;          // kAliases: its PoolAliasBindings, in their order
    u16 height = 0;
}};
// A PoolAliasBinding: a name a jigsaw may say for a pool - a word of tpl::kNames (a group has none:
// 0xFFFE) - and the pool it stands for in one structure. kDirect: kPools[first]. kRandom: one of
// kAliasEntries[first .. first + count), drawn by weight, whose `a` is the pool. kRandomGroup: one
// such entry drawn, which is a group of bindings - kAliasGroups[a .. a + n), groups among them - all of which hold.
enum class AliasKind : u8 {{ kDirect, kRandom, kRandomGroup }};
struct Alias {{
    AliasKind kind;
    u16 alias;
    u16 first, count;
    i32 total;
}};
struct AliasEntry {{
    u16 a, n;
    i32 weight;
}};

inline constexpr Element kElements[{max(1, len(self.elements))}] = {{
"""]
        for kind, rigid, liquid, a, first, count, p_first, p_count, at, size, what in self.elements:
            out.append(f"    {{ElementType::{kind}, {str(rigid).lower()}, {liquid}, {first if kind == 'kList' else a}, {count}, {p_first}, {p_count}, {at}, {size}}},"
                       f"  // {strip(what)}\n")
        out.append(f"}};\ninline constexpr u16 kChildren[{max(1, len(self.children))}] = {{{', '.join(map(str, self.children))}}};\n")
        flat, rows = [], []
        for name, fallback, by_weight in self.pools:
            fallback = fallback if ":" in fallback else "minecraft:" + fallback
            sizes = [self.size_y(e) for e in by_weight if self.elements[e][0] != "kEmpty"]
            rows.append((name, self.pool_of.get(fallback, 0xFFFF), len(flat), len(by_weight), max(sizes, default=0)))
            flat += by_weight
        out.append(f"inline constexpr u32 kPoolCount = {len(rows)};\ninline constexpr Pool kPools[{max(1, len(rows))}] = {{\n")
        out += [f"    {{{cstr(name)}, {fallback}, {first}, {count}, {tallest}}},\n" for name, fallback, first, count, tallest in rows]
        out.append("};\n")
        out.append(f"inline constexpr u16 kPoolElements[{max(1, len(flat))}] = {{\n")
        out += ["    " + ", ".join(map(str, flat[i:i + 32])) + ",\n" for i in range(0, len(flat), 32)]
        out.append("};\n")
        # The pool each jigsaw of the template tables draws from: a row of kPools by a word of tpl::kNames.
        pool_of_word = [0xFFFF] * max(1, len(names))
        for word, at in names.items():
            if word in self.pool_of:
                pool_of_word[at] = self.pool_of[word]
        out.append(f"// The pool a word of tpl::kNames is the name of: a row of kPools, or 0xFFFF.\n"
                   f"inline constexpr u16 kPoolOfName[{len(pool_of_word)}] = {{\n")
        out += ["    " + ", ".join(map(str, pool_of_word[i:i + 32])) + ",\n" for i in range(0, len(pool_of_word), 32)]
        out.append("};\n")
        empty = self.pool_of.get("minecraft:empty", 0xFFFF)
        out.append(f"inline constexpr u16 kEmptyPool = {empty};  // Pools.EMPTY\n")
        front = [DIRECTIONS.index(o.split("_")[0]) for o in ORIENTATIONS]
        top = [DIRECTIONS.index(o.split("_")[1]) for o in ORIENTATIONS]
        jigsaw_first = min(s["id"] for s in t.blocks.blocks["minecraft:jigsaw"]["states"])
        out.append(f"""
// JigsawBlock.getFrontFacing and getTopFacing, by a jigsaw's state less kJigsawFirst: a direction, by its ordinal.
inline constexpr u16 kJigsawFirst = {jigsaw_first};
inline constexpr u8 kFront[12] = {{{', '.join(map(str, front))}}};
inline constexpr u8 kTop[12] = {{{', '.join(map(str, top))}}};
// The state FeaturePoolElement makes a jigsaw of: it looks down, its top to the south.
inline constexpr u16 kJigsawDownSouth = {jigsaw_first + ORIENTATIONS.index("down_south")};
inline constexpr u16 kEmptyName = {said("minecraft:empty")};  // JigsawBlockEntity.EMPTY_ID, as a word of tpl::kNames
inline constexpr u16 kStructureVoid = {t.blocks.state("minecraft:structure_void")};

// The jigsaw structures, by Structure::param of proto::gen::worldgen::structure.
inline constexpr Structure kStructures[{max(1, len(self.structures))}] = {{
""")
        for name, pool, start_jigsaw, depth, low, high, hack, heightmap, horizontal, vertical, bottom, top_pad, waterlog, first_alias, alias_count in self.structures:
            pool = pool if ":" in pool else "minecraft:" + pool
            if pool not in self.pool_of:
                die(f"gen_jigsaw: {name} starts with the pool {pool}, which there is none of")
            word = 0xFFFF if start_jigsaw is None else said(start_jigsaw)
            out.append(f"    {{{self.pool_of[pool]}, {word}, {depth}, {low}, {high}, {str(hack).lower()}, {'::proto::gen::worldgen::' + HEIGHTMAPS[heightmap] if heightmap else 0}, "
                       f"{horizontal}, {vertical}, {bottom}, {top_pad}, {str(waterlog).lower()}, {first_alias}, {alias_count}}},  // {name}\n")
        out.append("};\n")

        def pool_row(pool: str) -> int:
            if pool not in self.pool_of:
                die(f"gen_jigsaw: an alias names the pool {pool}, which there is none of")
            return self.pool_of[pool]

        def alias_row(row) -> str:
            kind, alias, first, count, total = row
            return f"{{AliasKind::{kind}, {said(alias) if alias else 0xFFFE}, {pool_row(first) if kind == 'kDirect' else first}, {count}, {total}}}"

        out.append(f"inline constexpr Alias kAliases[{max(1, len(self.alias_rows))}] = {{{', '.join(alias_row(r) for r in self.alias_rows)}}};\n")
        out.append(f"inline constexpr Alias kAliasGroups[{max(1, len(self.alias_groups))}] = {{{', '.join(alias_row(r) for r in self.alias_groups)}}};\n")
        out.append(f"inline constexpr AliasEntry kAliasEntries[{max(1, len(self.alias_entries))}] = {{"
                   + ", ".join(f"{{{pool_row(a) if isinstance(a, str) else a}, {n}, {weight}}}" for a, n, weight in self.alias_entries) + "};\n")
        out.append("""
inline constexpr unsigned char kTagBytes[] = {
#embed "worldgen_jigsaw.bin"
};

}  // namespace proto::gen::worldgen::jigsaw
""")
        return {"worldgen_jigsaw.hpp": "".join(out), "worldgen_jigsaw.bin": bytes(self.held) or b"\0",
                "_jigsaw_params": {name: i for i, (name, *_) in enumerate(self.structures)}}
