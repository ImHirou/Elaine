# SPDX-License-Identifier: GPL-3.0-or-later
"""The tables of structure templates (gen_features.py's FeatureTables is one of these too): the templates the
features place - TemplateFeature, FossilFeature - their processors, and how a block state turns.

A template is the jar's .nbt as the game holds it once it is loaded: `mcgen.py worldgen` writes each one's
blocks in the order StructureTemplate keeps them (features.json, "templates"), and BlockState.rotate of every
state it changes ("rotations"); here they become rows. What placing one *does* is src/worldgen/template.cpp.
"""
from __future__ import annotations

import gzip
import struct
import zipfile

from mcgen import die, jar_for, vdir

TAG_KINDS = ["kBlockEntity", "kMarker", "kJigsaw", "kNothing"]


def nbt_entries(data: bytes) -> dict:
    """The entries of a compound as the extractor writes an entity's (binary NBT), for what the generator looks at in
    one: compounds as dicts, lists as lists, numbers and strings as they are."""
    at = 0

    def take(fmt: str):
        nonlocal at
        value, = struct.unpack_from(">" + fmt, data, at)
        at += struct.calcsize(">" + fmt)
        return value

    def text() -> str:
        nonlocal at
        n = take("H")
        at += n
        return data[at - n:at].decode()

    def value(kind: int):
        nonlocal at
        if 1 <= kind <= 6:
            return take("bhiqfd"[kind - 1])
        if kind == 7:
            n = take("i")
            at += n
            return list(data[at - n:at])
        if kind == 8:
            return text()
        if kind == 9:
            of, n = take("b"), take("i")
            return [value(of) for _ in range(n)]
        if kind == 10:
            return compound(False)
        if kind in (11, 12):
            return [take("iq"[kind - 11]) for _ in range(take("i"))]
        die(f"gen_templates: an entity's tag has an entry of kind {kind}")

    def compound(top: bool) -> dict:
        out = {}
        while at < len(data):
            kind = take("b")
            if kind == 0:
                return out
            name = text()
            out[name] = value(kind)
        if not top:
            die("gen_templates: an entity's tag ends in the middle of a compound")
        return out

    return compound(True)


def saved_tags(data: bytes) -> dict[tuple, bytes]:
    """Of a template's .nbt (binary NBT, inflated) what each block carries besides its state: by the block's place the entries of
    its `nbt`, byte for byte."""

    def text(at: int) -> tuple[str, int]:
        n = struct.unpack_from(">H", data, at)[0]
        return data[at + 2:at + 2 + n].decode(), at + 2 + n

    def skip(kind: int, at: int) -> int:
        if 1 <= kind <= 6:
            return at + (1, 2, 4, 8, 4, 8)[kind - 1]
        if kind == 8:
            return at + 2 + struct.unpack_from(">H", data, at)[0]
        if kind == 9:
            of, n = struct.unpack_from(">bi", data, at)
            at += 5
            for _ in range(n):
                at = skip(of, at)
            return at
        if kind == 10:
            while data[at] != 0:
                inner = data[at]
                at = skip(inner, text(at + 1)[1])
            return at + 1
        n = struct.unpack_from(">i", data, at)[0]
        return at + 4 + n * {7: 1, 11: 4, 12: 8}[kind]

    out: dict[tuple, bytes] = {}
    at = text(1)[1]   # (the root's name)
    while data[at] != 0:
        kind = data[at]
        name, at = text(at + 1)
        if name != "blocks":
            at = skip(kind, at)
            continue
        of, n = struct.unpack_from(">bi", data, at)
        at += 5
        for _ in range(n):
            pos = tag = None
            while data[at] != 0:
                inner = data[at]
                entry, at = text(at + 1)
                end = skip(inner, at)
                if entry == "pos":
                    pos = struct.unpack_from(">3i", data, at + 5)
                elif entry == "nbt":
                    tag = data[at:end - 1]
                at = end
            at += 1
            if tag is not None:
                out[pos] = tag
    return out


class TemplateBlob:
    """Every structure template of the game as `mcgen.py worldgen` wrote it down (templates.bin: the layout is in
    WorldgenStructures.templates), and of those the ones src/worldgen is given - in the order they are asked for."""

    def __init__(self, version: str):
        path = vdir(version) / "worldgen" / "templates.bin"
        if not path.exists():
            die("gen_templates: worldgen/templates.bin is missing - run: mcgen.py worldgen")
        data = path.read_bytes()
        if data[:8] != b"WGTMPL03":
            die("gen_templates: worldgen/templates.bin is not this generator's - run: mcgen.py worldgen")
        at = 8

        def i32() -> int:
            nonlocal at
            at += 4
            return struct.unpack_from("<i", data, at - 4)[0]

        def u8() -> int:
            nonlocal at
            at += 1
            return data[at - 1]

        def raw(n: int) -> bytes:
            nonlocal at
            at += n
            return data[at - n:at]

        text = lambda: raw(i32()).decode()
        self.all: dict[str, dict] = {}
        for _ in range(i32()):
            name = text()
            size = (i32(), i32(), i32())
            tags = []
            for _ in range(i32()):
                kind = u8()
                if kind == 0:
                    tags.append({"kind": 0, "id": text(), "draws": u8(), "keeps": u8(), "bytes": raw(i32())})
                elif kind == 1:
                    tags.append({"kind": 1, "word": text()})
                elif kind == 2:
                    tags.append({"kind": 2, "name": text(), "target": text(), "pool": text(), "joint": text(), "state": i32(),
                                 "placement_priority": i32(), "selection_priority": i32()})
                elif kind == 3:
                    tags.append({"kind": 3})
                else:
                    die(f"gen_templates: {name} has a tag of kind {kind}")
            palettes = [raw(i32() * 11) for _ in range(i32())]
            entities = []
            for _ in range(i32()):
                x, y, z = struct.unpack_from("<3d", data, at)
                at += 24
                bx, by, bz = i32(), i32(), i32()
                yaw, pitch = struct.unpack_from("<2f", data, at)
                at += 8
                entities.append({"pos": (x, y, z), "block": (bx, by, bz), "yaw": yaw, "pitch": pitch, "block_pos": u8(), "bonus": u8(), "id": text(),
                                 "bytes": raw(i32())})
            self.all[name] = {"size": size, "tags": tags, "palettes": palettes, "entities": entities}
        if at != len(data):
            die("gen_templates: worldgen/templates.bin does not end where its templates do")
        self.ids: dict[str, int] = {}
        self.jar = jar_for(version, client=False)

    def add(self, name: str) -> int:
        name = name if ":" in name else "minecraft:" + name
        if name not in self.ids:
            if name not in self.all:
                die(f"gen_templates: the structure template {name}: the game has none of that name")
            if any(v > 255 for v in self.all[name]["size"]) or len(self.all[name]["palettes"]) > 255:
                die(f"gen_templates: {name} is larger than a table's bytes count")
            self.ids[name] = len(self.ids)
        return self.ids[name]

    def size(self, name: str) -> tuple[int, int, int]:
        return self.all[name if ":" in name else "minecraft:" + name]["size"]

    def blocks(self):
        """(x, y, z, state, tag) of every block of every palette of the templates that were asked for."""
        for name in self.ids:
            for palette in self.all[name]["palettes"]:
                yield from struct.iter_unpack("<3Bii", palette)

    def states(self) -> set[int]:
        """Every state a template that was asked for can put down."""
        out = {state for _, _, _, state, _ in self.blocks()}
        for name in self.ids:
            out |= {tag["state"] for tag in self.all[name]["tags"] if tag["kind"] == 2 and tag["state"] >= 0}
        return out

    def emit(self, hdr: str) -> dict:
        names: dict[str, int] = {}
        self.names = names   # (gen_jigsaw.py looks words up)
        word = lambda s: names.setdefault(s, len(names))
        held = bytearray()
        blocks = bytearray()
        rows, palettes, tags, jigsaws, entities = [], [], [], [], []
        held_at: dict[bytes, int] = {}
        jar = zipfile.ZipFile(self.jar)

        def as_saved(tag: int) -> tuple[int, int]:
            """Where the bytes are that the block of that tag carries in the template's file (of a jigsaw, a structure block: what
            `/place template` gives their block entities - a structure's own code takes the words instead)."""
            nonlocal saved
            if saved is None:
                saved = saved_tags(gzip.decompress(jar.read(f"data/minecraft/structure/{name.removeprefix('minecraft:')}.nbt")))
            at = next(((x, y, z) for palette in made["palettes"] for x, y, z, _, t in struct.iter_unpack("<3Bii", palette) if t == tag + 1), None)
            if at is None or at not in saved:
                die(f"gen_templates: {name} has a tag that no block of its file has")
            entries = saved[at]
            if entries not in held_at:
                held_at[entries] = len(held)
                held.extend(entries)
            return held_at[entries], len(entries)

        for name in self.ids:
            made = self.all[name]
            saved = None
            first_tag = len(tags)
            for number, tag in enumerate(made["tags"]):
                if tag["kind"] == 0:
                    tags.append((0, tag["draws"], tag["keeps"], word(tag["id"]), len(held), len(tag["bytes"]), 0))
                    held += tag["bytes"]
                elif tag["kind"] == 1:
                    tags.append((1, 0, 0, word(tag["word"]), *as_saved(number), 0))
                elif tag["kind"] == 2:
                    tags.append((2, 0, 0, 0, *as_saved(number), len(jigsaws)))
                    if tag["joint"] not in ("rollable", "aligned"):
                        die(f"gen_templates: a jigsaw of {name} is joined {tag['joint']}: JigsawBlockEntity.JointType had rollable and aligned")
                    jigsaws.append((word(tag["name"]), word(tag["target"]), word(tag["pool"]), "true" if tag["joint"] == "rollable" else "false",
                                    tag["state"] if tag["state"] >= 0 else 0xFFFF, tag["placement_priority"], tag["selection_priority"]))
                else:
                    tags.append((3, 0, 0, 0, *as_saved(number), 0))
            first_palette = len(palettes)
            for palette in made["palettes"]:
                palettes.append((len(blocks) // 8, len(palette) // 11))
                for x, y, z, state, tag in struct.iter_unpack("<3Bii", palette):
                    if not 0 <= state < 65535 or not 0 <= tag < 65536:
                        die(f"gen_templates: {name} has a block that 16 bits do not count")
                    blocks += struct.pack("<3BxHH", x, y, z, state, tag)
            first_entity = len(entities)
            for e in made["entities"]:
                # What src/worldgen/mobs.cpp (Finalizing) takes for granted of a mob that a template holds.
                if e["id"] == "minecraft:piglin":
                    # (What a piglin draws as it spawns goes by what it holds and wears.)
                    saved = nbt_entries(e["bytes"])
                    if set(saved.get("equipment", {})) != {"mainhand"} or saved.get("IsBaby"):
                        die(f"gen_templates: {name} has a piglin that is young, or holds no weapon, or wears something: "
                            "src/worldgen/mobs.cpp draws for one that is grown, armed and bare")
                elif e["id"] in ("minecraft:villager", "minecraft:zombie_villager"):
                    # (VillagerDataHolder.finalizeVillagerType: one that says nothing of its kind is made one of the biome's.
                    # And an igloo's two are told from a village's by their trade: finalize_kept.)
                    kind = nbt_entries(e["bytes"]).get("VillagerData")
                    if kind is None:
                        die(f"gen_templates: {name} has a {e['id'][10:]} that does not say what it is (VillagerData): "
                            "src/worldgen/mobs.cpp leaves it at what the template says")
                    if (kind.get("profession") == "minecraft:cleric") != name.startswith("minecraft:igloo/"):
                        die(f"gen_templates: {name} has a {e['id'][10:]} whose trade is {kind.get('profession')}: "
                            "src/worldgen/mobs.cpp takes the clerics for an igloo's, and nobody else")
                elif e["id"] == "minecraft:camel":
                    # (Camel.finalizeSpawn has it stand, by the clock of the game, which a chunk in the making does not know.)
                    if nbt_entries(e["bytes"]).get("LastPoseTick"):
                        die(f"gen_templates: {name} has a camel that says since when it lies or stands (LastPoseTick): "
                            "src/worldgen/mobs.cpp takes it to say nothing, which is to stand")
                entities.append((*e["pos"], *e["block"], e["yaw"], e["pitch"], e["block_pos"], e["bonus"], word(e["id"]), len(held), len(e["bytes"])))
                held += e["bytes"]
            rows.append((name, *made["size"], len(made["palettes"]), first_palette if made["palettes"] else 0, first_entity, len(made["entities"]), first_tag))
        if len(tags) > 65535 or len(names) > 65535 or len(jigsaws) > 65535:
            die("gen_templates: more tags, names or jigsaws than 16 bits count")
        cstr = lambda v: '"' + v.replace("\\", "\\\\").replace('"', '\\"') + '"'
        out = [hdr, f"""
// The structure templates of the game (tools/mcgen/gen_templates.py), as it holds them
// once they are loaded: made of worldgen/templates.bin, which `mcgen.py worldgen` writes of the
// jar's data/minecraft/structure/, and of those files. Included by src/worldgen/template_view.hpp only.

#include <string_view>

#include "base/types.hpp"

namespace proto::gen::worldgen::tpl {{

// A StructureTemplate: its size, its palettes - kPalettes[palette .. palette + palettes), of which
// one is drawn when it is placed - its entities, and where its tags begin (a block's tag t is
// kTags[tag + t - 1]). Without a palette it is none of the program's: `palette` is 0 - there is no such template -, or a data
// pack has it, in the slot before that one of worldgen::pack_templates.
struct Template {{
    std::string_view name;
    u8 size_x, size_y, size_z, palettes;
    u32 palette;
    u32 entity;
    u16 entities;
    u16 tag;
}};
// A palette: its blocks, kBlocks[first .. first + count), in the order they are kept, processed and set.
struct Palette {{
    u32 first, count;
}};
struct Block {{
    u8 x, y, z, spare;
    u16 state;
    u16 tag;  // 0: none
}};
// What a block carries besides its state. kBlockEntity: its block entity's tag - `name` is the block
// entity's type, kBytes[bytes .. bytes + len) what it saves once it has read the tag: the entries of
// its compound but for id, x, y, z and LootTableSeed; `draws`: placing it draws a seed for its loot,
// `keeps`: and the block entity keeps it (the tag names a loot table). kMarker: a structure block
// that marks a place for the piece's own code, `name` the word. kJigsaw: kJigsaws[jigsaw]. kNothing:
// a tag nothing reads. Of these three the bytes are the entries of the tag as the template's file has it.
enum class TagKind : u8 {{ {", ".join(TAG_KINDS)} }};
struct Tag {{
    TagKind kind;
    bool draws, keeps;
    u16 name;
    u32 bytes, len;
    u32 jigsaw;
}};
// A jigsaw block, as the game reads its tag (StructureTemplate.JigsawBlockInfo): its name, the name
// it looks for and the pool it draws from (kNames), whether what joins it may be turned about it
// (JointType.ROLLABLE), the state it becomes (0xFFFF: none - its tag names no state), its priorities.
struct Jigsaw {{
    u16 name, target, pool;
    bool rollable;
    u16 state;
    i32 placement_priority, selection_priority;
}};
// An entity of a template: where it stands and the block it is at, in the template; how it is
// turned; `block_pos`: its tag names the block it hangs at; `spawn_bonus`: it was saved with the bonus
// a mob is given as it spawns, and is not given another; `id` (kNames) what it is; and its tag
// but for Pos, UUID, Rotation and block_pos - the entries of the compound, kBytes[bytes .. bytes + len).
struct Entity {{
    double x, y, z;
    i32 block_x, block_y, block_z;
    float yaw, pitch;
    bool block_pos, spawn_bonus;
    u16 id;
    u32 bytes, len;
}};

inline constexpr u32 kTemplateCount = {len(rows)};
inline constexpr Template kTemplates[{max(1, len(rows))}] = {{
"""]
        out += [f"    {{{cstr(name)}, {sx}, {sy}, {sz}, {n}, {first}, {entity}, {count}, {tag}}},\n"
                for name, sx, sy, sz, n, first, entity, count, tag in rows]
        out.append(f"}};\ninline constexpr Palette kPalettes[{max(1, len(palettes))}] = {{" + ", ".join(f"{{{a}, {b}}}" for a, b in palettes) + "};\n")
        out.append(f"inline constexpr Tag kTags[{max(1, len(tags))}] = {{\n")
        out += [f"    {{TagKind::{TAG_KINDS[kind]}, {str(bool(draws)).lower()}, {str(bool(keeps)).lower()}, {name}, {at}, {n}, {jigsaw}}},\n"
                for kind, draws, keeps, name, at, n, jigsaw in tags]
        out.append(f"}};\ninline constexpr Jigsaw kJigsaws[{max(1, len(jigsaws))}] = {{" + ", ".join("{" + ", ".join(map(str, j)) + "}" for j in jigsaws) + "};\n")
        out.append(f"inline constexpr Entity kEntities[{max(1, len(entities))}] = {{\n")
        out += [f"    {{{x.hex()}, {y.hex()}, {z.hex()}, {bx}, {by}, {bz}, {cfloat(yaw)}, {cfloat(pitch)}, {str(bool(hangs)).lower()}, {str(bool(bonus)).lower()}, "
                f"{eid}, {at}, {n}}},\n" for x, y, z, bx, by, bz, yaw, pitch, hangs, bonus, eid, at, n in entities]
        out.append(f"}};\ninline constexpr std::string_view kNames[{max(1, len(names))}] = {{\n")
        out += [f"    {cstr(n)},\n" for n in names]
        out.append("""};
alignas(8) inline constexpr unsigned char kBlockBytes[] = {
#embed "worldgen_template_blocks.bin"
};
inline constexpr unsigned char kBytes[] = {
#embed "worldgen_template_bytes.bin"
};

}  // namespace proto::gen::worldgen::tpl
""")
        return {"worldgen_templates.hpp": "".join(out), "worldgen_template_blocks.bin": bytes(blocks) or b"\0" * 8,
                "worldgen_template_bytes.bin": bytes(held) or b"\0"}


def cfloat(v: float) -> str:
    return struct.unpack("<f", struct.pack("<f", v))[0].hex() + "f"


# BlackstoneReplaceProcessor: the map its constructor fills, which no file of the jar has - a block, and the block
# of blackstone it becomes (with the facing, the half and the slab's type it had, where it has them).
BLACKSTONE = {
    "cobblestone": "blackstone", "mossy_cobblestone": "blackstone", "stone": "polished_blackstone",
    "stone_bricks": "polished_blackstone_bricks", "mossy_stone_bricks": "polished_blackstone_bricks",
    "cobblestone_stairs": "blackstone_stairs", "mossy_cobblestone_stairs": "blackstone_stairs", "stone_stairs": "polished_blackstone_stairs",
    "stone_brick_stairs": "polished_blackstone_brick_stairs", "mossy_stone_brick_stairs": "polished_blackstone_brick_stairs",
    "cobblestone_slab": "blackstone_slab", "mossy_cobblestone_slab": "blackstone_slab", "smooth_stone_slab": "polished_blackstone_slab",
    "stone_slab": "polished_blackstone_slab", "stone_brick_slab": "polished_blackstone_brick_slab",
    "mossy_stone_brick_slab": "polished_blackstone_brick_slab", "stone_brick_wall": "polished_blackstone_brick_wall",
    "mossy_stone_brick_wall": "polished_blackstone_brick_wall", "cobblestone_wall": "blackstone_wall", "mossy_cobblestone_wall": "blackstone_wall",
    "chiseled_stone_bricks": "chiseled_polished_blackstone", "cracked_stone_bricks": "cracked_polished_blackstone_bricks", "iron_bars": "iron_chain",
}


class TemplateTables:
    def blackstone(self) -> list[tuple[int, int]]:
        """What BlackstoneReplaceProcessor makes of each state it changes: (state, the state it becomes), by state."""
        if not self.blackstone_states:
            for old, new in BLACKSTONE.items():
                # (StairBlock.FACING, StairBlock.HALF, SlabBlock.TYPE: by name - `half` is a door's too, of other values,
                # and no block of the map is one.)
                for s in self.blocks.blocks["minecraft:" + old]["states"]:
                    kept = {k: v for k, v in s.get("properties", {}).items() if k in ("facing", "half", "type")}
                    to = self.blocks.state({"id": "minecraft:" + new, "properties": kept})
                    self.blackstone_states.append((s["id"], to))
                    self.template_states.add(to)
            self.blackstone_states.sort()
        return self.blackstone_states

    def init_templates(self) -> None:
        self.blackstone_states: list[tuple[int, int]] = []
        from gen_features import Pool
        self.blob = TemplateBlob(self.version)
        self.template_states: set[int] = set()    # every state a processor can put down
        self.processors, self.processor_rules, self.position_tests = Pool(), Pool(), Pool()
        self.processor_lists: dict[str, tuple[int, int]] = {}
        self.loot_tables: list[str] = [""]
        self.template_entries, self.template_features, self.fossils, self.fossil_templates = Pool(), Pool(), Pool(), Pool()

    def template(self, name: str) -> int:
        return self.blob.add(name)

    def loot_table(self, name: str) -> int:
        if name not in self.loot_tables:
            self.loot_tables.append(name)
        return self.loot_tables.index(name)

    def processor_list(self, value) -> tuple[int, int]:
        """A Holder<StructureProcessorList>: a name, or {processors: [...]}. (first, count) of kProcessors."""
        key = value if isinstance(value, str) else None
        if key is not None:
            if key in self.processor_lists:
                return self.processor_lists[key]
            value = self.load("processor_list", key)
        if not isinstance(value, dict) or set(value) != {"processors"}:
            die(f"gen_features: a list of processors written as {str(value)[:200]}")
        rows = []
        for p in value["processors"]:
            kind = p.get("processor_type", "").removeprefix("minecraft:")
            if kind == "block_ignore":
                if set(p) != {"processor_type", "blocks"}:
                    die(f"gen_features: a block_ignore processor written as {p!r}")
                rows.append(("kBlockIgnore", 0.0, self.block_set(p["blocks"]), 0, 0))
            elif kind == "block_age":
                if set(p) != {"processor_type", "mossiness"}:
                    die(f"gen_features: a block_age processor written as {p!r}")
                rows.append(("kBlockAge", float(p["mossiness"]), 0, 0, 0))
            elif kind == "lava_submerged_block":
                if set(p) != {"processor_type"}:
                    die(f"gen_features: a {kind} processor written as {p!r}")
                rows.append(("kLavaSubmerged", 0.0, 0, 0, 0))
            elif kind == "blackstone_replace":
                if set(p) != {"processor_type"}:
                    die(f"gen_features: a {kind} processor written as {p!r}")
                self.blackstone()
                rows.append(("kBlackstoneReplace", 0.0, 0, 0, 0))
            elif kind == "capped":
                if set(p) != {"processor_type", "delegate", "limit"} or not isinstance(p["limit"], int):
                    die(f"gen_features: a capped processor written as {p!r}: src/worldgen/template.cpp caps at a number")
                inner_first, inner_count = self.processor_list({"processors": [p["delegate"]]})
                inner = self.processors.rows[inner_first]
                if inner_count != 1 or inner[0] != "kRule":
                    die("gen_features: a capped processor over another than a rule processor: src/worldgen/template.cpp has none")
                rows.append(("kCapped", 0.0, p["limit"], inner_first, 1))
            elif kind == "block_rot":
                if not set(p) <= {"processor_type", "integrity", "rottable_blocks"}:
                    die(f"gen_features: a block_rot processor written as {p!r}")
                rottable = 1 + self.block_set(p["rottable_blocks"]) if "rottable_blocks" in p else 0
                rows.append(("kBlockRot", float(p["integrity"]), rottable, 0, 0))
            elif kind == "protected_blocks":
                if set(p) != {"processor_type", "value"}:
                    die(f"gen_features: a protected_blocks processor written as {p!r}")
                rows.append(("kProtectedBlocks", 0.0, self.block_set(p["value"]), 0, 0))
            elif kind == "rule":
                if set(p) != {"processor_type", "rules"}:
                    die(f"gen_features: a rule processor written as {p!r}")
                rules = []
                for rule in p["rules"]:
                    if not set(rule) <= {"input_predicate", "location_predicate", "output_state", "block_entity_modifier", "position_predicate"}:
                        die(f"gen_features: a processor's rule written as {rule!r}")
                    # PosRuleTest: always true, or AxisAlignedLinearPosTest - likelier the farther along an axis the
                    # block is from the place its structure started at.
                    position = 0
                    where = rule.get("position_predicate", {"predicate_type": "minecraft:always_true"})
                    kind = where.get("predicate_type", "").removeprefix("minecraft:")
                    if kind == "axis_aligned_linear_pos":
                        if not set(where) <= {"predicate_type", "min_chance", "max_chance", "min_dist", "max_dist", "axis"} or where.get("axis", "y") not in "xyz":
                            die(f"gen_features: a position test written as {where!r}")
                        position = 1 + self.position_tests.add((cfloat(float(where.get("min_chance", 0.0))), cfloat(float(where.get("max_chance", 0.0))),
                                                                 where.get("min_dist", 0), where.get("max_dist", 0), "xyz".index(where.get("axis", "y"))))
                    elif kind != "always_true":
                        die(f"gen_features: a processor's rule asks where a block is by {kind}: src/worldgen/template.cpp has no such test")
                    loot = 0
                    modifier = rule.get("block_entity_modifier", {"type": "minecraft:passthrough"})
                    if modifier["type"] == "minecraft:append_loot":
                        loot = self.loot_table(modifier["loot_table"])
                    elif modifier["type"] != "minecraft:passthrough":
                        die(f"gen_features: a processor's rule changes a block entity by {modifier['type']}")
                    output = self.blocks.state(rule["output_state"])
                    self.template_states.add(output)
                    rules.append((self.rule(rule["input_predicate"], drawn=True), self.rule(rule["location_predicate"], drawn=True), output, loot, position))
                rows.append(("kRule", 0.0, 0, self.processor_rules.run(rules), len(rules)))
            else:
                die(f"gen_features: a structure processor of the type {kind}: src/worldgen/template.cpp has none")
        made = (self.processors.run(rows), len(rows))
        if key is not None:
            self.processor_lists[key] = made
        return made

    def template_feature(self, value) -> tuple:
        self.need("template", value, {"templates"}, {"processors"})
        entries, total = [], 0
        for entry in value["templates"]:
            if set(entry) != {"data", "weight"} or not set(entry["data"]) <= {"id", "rotations"}:
                die(f"gen_features: a template of a feature written as {entry!r}")
            if "rotations" in entry["data"]:
                die("gen_features: a template of a feature names its rotations: src/worldgen/template.cpp draws one of all four")
            entries.append((self.template(entry["data"]["id"]), int(entry["weight"])))
            total += int(entry["weight"])
        first, count = self.processor_list(value["processors"]) if "processors" in value else (0, 0)
        row = (self.template_entries.run(entries), len(entries), total, first, count)
        return ("kTemplate", self.template_features.run([row]), 0, 0)

    def fossil(self, value) -> tuple:
        self.need("fossil", value, {"fossil_structures", "overlay_structures", "fossil_processors", "overlay_processors", "max_empty_corners_allowed"})
        if len(value["fossil_structures"]) != len(value["overlay_structures"]) or not value["fossil_structures"]:
            die("gen_features: a fossil's structures and their overlays are not as many (FossilFeature.CODEC refuses it)")
        pairs = [(self.template(a), self.template(b)) for a, b in zip(value["fossil_structures"], value["overlay_structures"])]
        fossil, overlay = self.processor_list(value["fossil_processors"]), self.processor_list(value["overlay_processors"])
        row = (self.fossil_templates.run(pairs), len(pairs), *fossil, *overlay, int(value["max_empty_corners_allowed"]))
        return ("kFossil", self.fossils.run([row]), 0, 0)


def takes_water(t) -> int:
    """The states SimpleWaterloggedBlock.placeLiquid waterlogs when it is handed water: a block of the interface
    that is dry - but a double slab, whose class says no. (Every state: what a template puts down is checked
    against the classes that say otherwise, in emit_templates.)"""
    import gamedata
    game = {b["name"]: b for b in gamedata.load(t.version, "blocks")["blocks"]}
    bits = 0
    for name, block in t.blocks.blocks.items():
        if "SimpleWaterloggedBlock" not in game[name]["interfaces"]:
            continue
        for s in block["states"]:
            if s["properties"].get("waterlogged") != "false":
                continue
            if "SlabBlock" in game[name]["class"] and s["properties"]["type"] == "double":
                continue
            bits |= 1 << s["id"]
    return bits


def liquid_containers(t) -> int:
    """The states of the blocks a fluid is handed to (LiquidBlockContainer)."""
    import gamedata
    game = {b["name"]: b for b in gamedata.load(t.version, "blocks")["blocks"]}
    return sum(1 << s["id"] for name, block in t.blocks.blocks.items() if "LiquidBlockContainer" in game[name]["interfaces"] for s in block["states"])


def falling_blocks(t) -> int:
    """The states of the blocks that fall (instanceof FallingBlock)."""
    import gamedata
    game = {b["name"]: b for b in gamedata.load(t.version, "blocks")["blocks"]}
    return sum(1 << s["id"] for name, block in t.blocks.blocks.items() if "FallingBlock" in game[name]["class"] for s in block["states"])


def check_block_entities(t) -> None:
    """A block entity a processor's rule fills is one src/worldgen/template.cpp can write the tag of: a brushable block's.
    (A rule that makes a block with a block entity and fills nothing leaves the tag the template's block had - a village's
    campfire that is put out: template.cpp keeps it where the block is the same, and counts what it has no word for.)"""
    import gamedata
    game = {b["name"]: b for b in gamedata.load(t.version, "blocks")["blocks"]}
    name_of = {s["id"]: name for name, block in t.blocks.blocks.items() for s in block["states"]}
    entity = lambda state: game[name_of[state]].get("block_entity_type")
    for _, _, output, loot, _ in t.processor_rules.rows:
        if loot and entity(output) != "minecraft:brushable_block":
            die(f"gen_features: a processor's rule makes {name_of[output]}, with a block entity src/worldgen/template.cpp cannot write")


# Blocks that take a fluid in a way of their own (LiquidBlockContainer without SimpleWaterloggedBlock) and may stand
# in a template all the same, because their placeLiquid does nothing: each was read.
OWN_LIQUID_WAYS: set[str] = {"minecraft:seagrass", "minecraft:tall_seagrass", "minecraft:kelp", "minecraft:kelp_plant"}


def check_liquids(t) -> None:
    """A block of a template that takes a fluid does so as SimpleWaterloggedBlock says - or its class is one the
    port knows (a slab). Anything else stops the run: StructureTemplate.placeInWorld hands such a block the fluid
    it was put into, and src/worldgen/template.cpp knows the one way."""
    import gamedata
    from gen import classes_declaring
    game = {b["name"]: b for b in gamedata.load(t.version, "blocks")["blocks"]}
    name_of = {s["id"]: name for name, block in t.blocks.blocks.items() for s in block["states"]}
    states = t.template_states | t.blob.states()
    containers = sorted({name_of[state] for state in states if "LiquidBlockContainer" in game[name_of[state]]["interfaces"]})
    classes = set()
    for name in containers:
        if "SimpleWaterloggedBlock" not in game[name]["interfaces"]:
            if name not in OWN_LIQUID_WAYS:
                die(f"gen_features: {name} stands in a structure template and takes a fluid in a way of its own: read its placeLiquid, and enter it in OWN_LIQUID_WAYS")
            continue
        classes |= set(game[name]["class"]) - {"Block", "BlockBehaviour"}
    if classes:
        says = {c.rsplit(".", 1)[1] for c in classes_declaring(t.version, {"net.minecraft.world.level.block." + c for c in classes}, "placeLiquid")}
        if not says <= {"SlabBlock", "CampfireBlock", "CandleBlock"}:   # (a double slab takes none; a campfire or a candle that takes water goes out)
            die(f"gen_features: placeLiquid is declared by {sorted(says)}, of blocks that stand in structure templates: read the class")


def emit_age(t, out: list[str]) -> None:
    """What BlockAgeProcessor makes of a block: the states its code names, and withPropertiesOf for the stairs,
    slabs and walls it turns mossy."""
    state = lambda name, **properties: t.blocks.state({"id": "minecraft:" + name, "properties": properties})

    def kept(value) -> int:
        source = {"type": "minecraft:matching_blocks", "blocks": value}
        t.extra_tests.append(source)
        return t.sets.keep(t.sets.blocks_in(value), source)

    pairs = []
    for tag, to in (("stairs", "mossy_stone_brick_stairs"), ("slabs", "mossy_stone_brick_slab"), ("walls", "mossy_stone_brick_wall")):
        target = t.blocks.blocks["minecraft:" + to]
        names = {p for s in target["states"] for p in s.get("properties", {})}
        for name in sorted(t.sets._tagged(t.sets.block_tags, "minecraft:" + tag, "block")):
            for s in t.blocks.blocks[name]["states"]:
                # (BlockBehaviour.withPropertiesOf: every property both blocks have)
                pairs.append((s["id"], t.blocks.state({"id": "minecraft:" + to, "properties": {k: v for k, v in s.get("properties", {}).items() if k in names}})))
    pairs.sort()
    directions = ["north", "east", "south", "west"]   # Direction.Plane.HORIZONTAL
    halves = ["top", "bottom"]                         # Half.values()
    if t.blocks.blocks["minecraft:stone_brick_stairs"]["properties"]["half"] != halves:
        die("gen_templates: the halves of stairs are not top, then bottom")
    stairs = lambda name: "{" + ", ".join("{" + ", ".join(str(state(name, facing=d, half=h)) for h in halves) + "}" for d in directions) + "}"
    out.append(f"""
// BlockAgeProcessor: what its code names, and what a state of stairs, a slab or a wall is as one of
// mossy stone bricks (withPropertiesOf: kMossy, pairs in the order of the first).
namespace age {{
inline constexpr u32 kSetStone = {kept(["minecraft:stone_bricks", "minecraft:stone", "minecraft:chiseled_stone_bricks"])};
inline constexpr u32 kSetStairs = {kept("#minecraft:stairs")}, kSetSlabs = {kept("#minecraft:slabs")}, kSetWalls = {kept("#minecraft:walls")};
inline constexpr u32 kSetObsidian = {kept(["minecraft:obsidian"])};
inline constexpr u16 kCrackedStoneBricks = {state("cracked_stone_bricks")}, kMossyStoneBricks = {state("mossy_stone_bricks")};
inline constexpr u16 kStoneSlab = {state("stone_slab")}, kStoneBrickSlab = {state("stone_brick_slab")}, kMossyStoneBrickSlab = {state("mossy_stone_brick_slab")};
inline constexpr u16 kCryingObsidian = {state("crying_obsidian")};
// Stairs that look one of four ways (north, east, south, west) and are of the top or the bottom half.
inline constexpr u16 kStoneBrickStairs[4][2] = {stairs("stone_brick_stairs")};
inline constexpr u16 kMossyStoneBrickStairs[4][2] = {stairs("mossy_stone_brick_stairs")};
inline constexpr u32 kMossyCount = {len(pairs)};
inline constexpr u16 kMossy[{len(pairs)}][2] = {{{", ".join(f"{{{a}, {b}}}" for a, b in pairs)}}};
}}  // namespace age
""")


def emit_templates(t, out: list[str]) -> None:
    check_liquids(t)
    check_block_entities(t)
    out.append("""
// ---------------------------------------------------------------------------------------------
// Structure templates (tools/mcgen/gen_templates.py): what src/worldgen/template.cpp places.

// StructureProcessor: what becomes of a block of a template before it is set. kBlockIgnore: nothing,
// where it is of the set. kBlockRot: it is kept with the chance `value` (of the blocks of set - 1
// only, where set is not 0). kProtectedBlocks: nothing, where what is in the world is of the set.
// kRule: kProcessorRules[rules .. rules + rule_count), the first that holds says what the block
// becomes. kBlockAge: stone cracks and gathers moss, `value` its mossiness. kLavaSubmerged: lava
// stays where the block does not fill its place. kCapped: what kProcessors[rules] makes of them, for no more than
// `number` blocks of the whole template - or as many as are drawn of kInts[set - 1], where set is not 0.
// kBlackstoneReplace: stone becomes blackstone (kBlackstone). And two that no file of the game names,
// which a piece of a jigsaw structure has (SinglePoolElement.getSettings): kJigsawReplacement - a
// jigsaw block becomes the state it names; kGravity - a block lies on the ground of its column (world::heightmap `set`), as
// high over it as it is in the template and `number` more (GravityProcessor: there on WORLD_SURFACE_WG, -1).
enum class ProcessorOp : u8 {
    kBlockIgnore, kBlockRot, kProtectedBlocks, kRule, kBlockAge, kLavaSubmerged, kCapped, kJigsawReplacement, kGravity, kBlackstoneReplace,
};
struct Processor {
    ProcessorOp op;
    float value;
    u16 set;
    u16 rules, rule_count;
    i32 number = 0;
};
enum class Gives : u8 { kNoMore, kNothing, kData };
struct ProcessorRule {
    u16 input, location;  // kRules: of the block that would be placed, of the block that is there
    u16 output_state;
    u16 loot_table;  // kLootTables: what AppendLoot gives the block entity (0: nothing)
    u16 position;    // 0: anywhere; or one more than a row of kPositionTests
    // What else it may do to what the block entity is to read, which no rule of the game does: Clear leaves nothing of it,
    // AppendStatic merges `data` into it - the entries of a compound, but for those that a block entity says itself.
    Gives gives = Gives::kNoMore;
    std::string_view data{};
};
// AxisAlignedLinearPosTest: a draw against a chance that goes from min_chance to max_chance as the block is
// from min_dist to max_dist blocks along the axis (0 x, 1 y, 2 z) from the place its structure refers to. LinearPosTest (3): from
// that place by all three together.
struct PositionTest {
    float min_chance, max_chance;
    i32 min_dist, max_dist;
    u8 axis;
};
// A list of processors: kProcessors[first .. first + count).
struct ProcessorList {
    u16 first, count;
};
// TemplateFeature: kTemplateEntries[entries .. + entry_count) - templates, one drawn by weight - turned any
// of four ways.
struct TemplateFeature {
    u16 entries, entry_count;
    i32 total_weight;
    u16 processors, processor_count;
};
// FossilFeature: kFossilTemplates[structures .. + count) - a fossil and what is laid over it.
struct FossilTemplates {
    u16 fossil, overlay;
};
struct Fossil {
    u16 structures, count;
    u16 fossil_processors, fossil_processor_count, overlay_processors, overlay_processor_count;
    i32 max_empty_corners_allowed;
};
""")
    emit_age(t, out)
    out.append(f"inline constexpr Processor kProcessors[{max(1, len(t.processors.rows))}] = {{"
               + ", ".join(f"{{ProcessorOp::{op}, {cfloat(integrity)}, {0 if op == 'kCapped' else in_set}, {rules}, {count}{f', {in_set}' if op == 'kCapped' else ''}}}" for op, integrity, in_set, rules, count in t.processors.rows) + "};\n")
    out.append("// BlackstoneReplaceProcessor: a state, and the state it becomes - in the order of the first.\n"
               "struct Replaced {\n    u16 from, to;\n};\n"
               f"inline constexpr u32 kBlackstoneCount = {len(t.blackstone_states)};\n"
               f"inline constexpr Replaced kBlackstone[{max(1, len(t.blackstone_states))}] = {{"
               + ", ".join(f"{{{a}, {b}}}" for a, b in t.blackstone_states) + "};\n")
    out.append(f"inline constexpr PositionTest kPositionTests[{max(1, len(t.position_tests.rows))}] = {{"
               + ", ".join("{" + ", ".join(map(str, r)) + "}" for r in t.position_tests.rows) + "};\n")
    out.append(f"inline constexpr ProcessorRule kProcessorRules[{max(1, len(t.processor_rules.rows))}] = {{"
               + ", ".join("{" + ", ".join(map(str, r)) + "}" for r in t.processor_rules.rows) + "};\n")
    out.append(f"inline constexpr std::string_view kLootTables[{len(t.loot_tables)}] = {{" + ", ".join(f'"{name}"' for name in t.loot_tables) + "};\n")
    out.append(f"inline constexpr Entry kTemplateEntries[{max(1, len(t.template_entries.rows))}] = {{"
               + ", ".join(f"{{{a}, {b}}}" for a, b in t.template_entries.rows) + "};\n")
    out.append(f"inline constexpr TemplateFeature kTemplateFeatures[{max(1, len(t.template_features.rows))}] = {{"
               + ", ".join("{" + ", ".join(map(str, r)) + "}" for r in t.template_features.rows) + "};\n")
    out.append(f"inline constexpr FossilTemplates kFossilTemplates[{max(1, len(t.fossil_templates.rows))}] = {{"
               + ", ".join(f"{{{a}, {b}}}" for a, b in t.fossil_templates.rows) + "};\n")
    out.append(f"inline constexpr Fossil kFossils[{max(1, len(t.fossils.rows))}] = {{"
               + ", ".join("{" + ", ".join(map(str, r)) + "}" for r in t.fossils.rows) + "};\n")
