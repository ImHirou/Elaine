# SPDX-License-Identifier: GPL-3.0-or-later
"""A data pack of structures that do what no file of the game's does: written anew for each run of `structure_probe.py ported --ours`.

    python3 tools/vanilla/structure_pack.py <folder>      # the pack, to be looked at

Each structure is there for some of what a file may say (docs/conventions/world-generation.md, "Structures of data packs"): when one of them
differs, its name says where to look. They are small, and stand far enough from one
another that where a player is taken to one the next is not of the world yet: a chunk is compared as generation left it.
"""
from __future__ import annotations

import gzip
import json
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()
import mcproto as mc  # noqa: E402
from terrain_probe import named  # noqa: E402

NS = "probe_structures"


class Template:
    """A structure template as a file has it: blocks by their places, each with what it carries."""

    def __init__(self, x: int, y: int, z: int, fill: str = "minecraft:stone_bricks"):
        self.size, self.blocks, self.entities, self.others = (x, y, z), {}, [], []
        for h in range(y):
            for a in range(x):
                for b in range(z):
                    edge = a in (0, x - 1) or b in (0, z - 1) or h == 0
                    self.blocks[(a, h, b)] = (fill if edge else "minecraft:air", {}, None)

    def put(self, at: tuple, block: str, tag: dict | None = None, **properties: str) -> "Template":
        self.blocks[at] = (f"minecraft:{block}", properties, tag)
        return self

    def jigsaw(self, at: tuple, faces: str, name: str, target: str, pool: str, becomes: str = "minecraft:stone_bricks", joint: str | None = "aligned",
               **more: int) -> "Template":
        tag = {"id": "minecraft:jigsaw", "name": full(name), "target": full(target), "pool": full(pool), "final_state": becomes, **more}
        if joint:
            tag["joint"] = joint
        return self.put(at, "jigsaw", tag, orientation=faces)

    def entity(self, at: tuple, tag: dict) -> "Template":
        self.entities.append({"pos": [float(v) for v in at], "blockPos": [int(v) for v in at], "nbt": tag})
        return self

    def also(self, **instead: str) -> "Template":
        """One palette more, in which the blocks that are called so are others."""
        self.others.append({f"minecraft:{k}": f"minecraft:{v}" for k, v in instead.items()})
        return self

    def file(self) -> bytes:
        states, blocks = [], []
        for at, (name, properties, tag) in self.blocks.items():
            if (name, properties) not in states:
                states.append((name, properties))
            block = {"pos": list(at), "state": states.index((name, properties))}
            if tag is not None:
                block["nbt"] = tag
            blocks.append(block)

        def palette(instead: dict) -> list:
            return [{"id": instead.get(name, name), **({"properties": properties} if properties else {})} for name, properties in states]
        said = {"size": list(self.size), "blocks": blocks, "entities": self.entities, "DataVersion": mc.META["world_version"]}
        said |= {"palettes": [palette({}), *(palette(o) for o in self.others)]} if self.others else {"palette": palette({})}
        return gzip.compress(named(said), mtime=0)


def full(name: str) -> str:
    return name if ":" in name else f"{NS}:{name}"


def single(template: str, processors="minecraft:empty", projection: str = "rigid", weight: int = 1, kind: str = "single", **more) -> dict:
    return {"weight": weight, "element": {"element_type": f"minecraft:{kind}_pool_element", "location": full(template), "projection": projection,
                                          "processors": processors, **more}}


def pool(*elements: dict, fallback: str = "minecraft:empty") -> dict:
    return {"fallback": fallback, "elements": list(elements)}


def state(said: str) -> str | dict:
    """"barrel[facing=up,open=false]" as BlockState.CODEC has it."""
    name, _, rest = said.partition("[")
    return {"id": f"minecraft:{name}", "properties": dict(p.split("=") for p in rest[:-1].split(","))} if rest else f"minecraft:{name}"


def rule(gives: str, block: str, becomes: str, location: dict | None = None, position: dict | None = None, tag: dict | None = None) -> dict:
    made = {"input_predicate": {"predicate_type": "minecraft:random_block_match", "block": f"minecraft:{gives}", "probability": 0.7} if block == "?"
            else {"predicate_type": "minecraft:block_match", "block": f"minecraft:{gives}"},
            "location_predicate": location or {"predicate_type": "minecraft:always_true"}, "output_state": state(becomes)}
    if position:
        made["position_predicate"] = position
    if tag:
        made["block_entity_modifier"] = tag
    return made


def rules(*of: dict) -> dict:
    return {"processor_type": "minecraft:rule", "rules": list(of)}


def jigsaw_structure(start: str, **more) -> dict:
    return {"type": "minecraft:jigsaw", "biomes": "#minecraft:is_overworld", "step": "surface_structures", "spawn_overrides": {}, "terrain_adaptation": "none",
            "start_pool": full(start), "size": 4, "start_height": {"absolute": 0}, "project_start_to_heightmap": "WORLD_SURFACE_WG",
            "max_distance_from_center": 60, "use_expansion_hack": False, **more}


def files() -> dict[str, bytes | dict]:
    """The pack, by the paths within data/probe_structures/."""
    out: dict[str, bytes | dict] = {}
    structures: dict[str, dict] = {}
    template = lambda name, t: out.__setitem__(f"structure/{name}.nbt", t.file())
    pool_of = lambda name, said: out.__setitem__(f"worldgen/template_pool/{name}.json", said)

    # doors: names that no jigsaw of the game's has, a joint that is not said, two priorities, a jigsaw that becomes what is none.
    template("hall", Template(7, 5, 7)
             .jigsaw((6, 1, 3), "east_up", "hall", "door", "rooms", placement_priority=1)
             .jigsaw((0, 1, 3), "west_up", "hall", "door", "rooms", selection_priority=2, becomes="minecraft:oak_planks")
             .jigsaw((3, 1, 6), "south_up", "hall", "hatch", "rooms", becomes="minecraft:no_such_block")
             .jigsaw((3, 1, 0), "north_up", "hall", "gate", "nowhere", becomes="minecraft:oak_log[axis=x]")
             .put((3, 1, 3), "lantern").put((2, 1, 2), "oak_stairs", facing="east", half="top", shape="straight", waterlogged="false"))
    template("room", Template(5, 4, 5, "minecraft:bricks")
             .jigsaw((0, 1, 2), "west_up", "door", "none", "minecraft:empty", becomes="minecraft:air", joint=None)
             .jigsaw((2, 3, 2), "up_north", "roof", "foot", "towers", joint=None))
    template("tower", Template(3, 7, 3, "minecraft:cobblestone").jigsaw((1, 0, 1), "down_south", "foot", "none", "minecraft:empty", joint="rollable"))
    template("shed", Template(4, 3, 4, "minecraft:spruce_planks").jigsaw((2, 1, 0), "north_up", "hatch", "none", "minecraft:empty"))
    pool_of("halls", pool(single("hall")))
    pool_of("rooms", pool(single("room", weight=2), single("shed", weight=2), fallback=f"{NS}:sheds"))
    pool_of("sheds", pool(single("shed")))
    pool_of("towers", pool(single("tower")))
    structures["doors"] = jigsaw_structure("halls", start_jigsaw_name=f"{NS}:hall", use_expansion_hack=True, terrain_adaptation="beard_thin")

    # cleared, added, looted, capped: what a rule does to what a block carries, over tags that are there and where there is none; what is capped.
    carried = Template(9, 4, 5)
    for x in range(1, 8):
        carried.put((x, 1, 1), "barrel", {"id": "minecraft:barrel", "Items": [{"Slot": mc.Byte(x), "count": x, "id": "minecraft:stick"}]} if x % 2 else
                    {"id": "minecraft:barrel", "LootTable": "minecraft:chests/simple_dungeon", "LootTableSeed": mc.Long(x)}, facing="up", open="false")
        carried.put((x, 1, 2), "chest", {"id": "minecraft:chest"} if x % 2 else None, facing="north", type="single", waterlogged="false")
        carried.put((x, 1, 3), "sand").put((x, 2, 3), "gravel")
    template("carried", carried)
    adds = {"type": "minecraft:append_static", "data": {"CustomName": "probe", "lock": {"items": "minecraft:stick"}}}
    for name, processors in {
            "cleared": [rules(rule("barrel", "=", "barrel[facing=up,open=false]", tag={"type": "minecraft:clear"}))],
            "added": [rules(rule("barrel", "?", "barrel[facing=up,open=false]", tag=adds), rule("chest", "=", "barrel", tag=adds))],
            "looted": [rules(rule("sand", "?", "suspicious_sand", tag={"type": "minecraft:append_loot", "loot_table": "minecraft:archaeology/desert_well"}),
                             rule("barrel", "=", "chest", tag={"type": "minecraft:append_loot", "loot_table": "minecraft:chests/igloo_chest"}),
                             rule("gravel", "=", "suspicious_gravel", tag={"type": "minecraft:append_static", "data": {
                                 "LootTable": "minecraft:archaeology/ocean_ruin_cold", "LootTableSeed": 7}}))],
            "capped": [{"processor_type": "minecraft:capped", "limit": {"type": "minecraft:uniform", "min_inclusive": 1, "max_inclusive": 3},
                        "delegate": rules(rule("chest", "=", "chest", tag=adds))},
                       {"processor_type": "minecraft:capped", "limit": 2, "delegate": rules(rule("sand", "=", "red_sand"))}]}.items():
        pool_of(name, pool(single("carried", {"processors": processors})))
        structures[name] = jigsaw_structure(name, size=1)

    # worn: every processor but those above, one over the other; rules that are made of rules, places that a chance goes by.
    template("worn", Template(11, 6, 5).put((5, 1, 2), "oak_log", axis="y").put((4, 1, 2), "stone_brick_stairs", facing="west", half="bottom", shape="straight",
                                                                              waterlogged="false"))
    near = {"predicate_type": "minecraft:linear_pos", "min_chance": 0.0, "max_chance": 0.9, "min_dist": 0, "max_dist": 12}
    along = {"predicate_type": "minecraft:axis_aligned_linear_pos", "axis": "x", "min_chance": 0.8, "max_chance": 0.1, "min_dist": 1, "max_dist": 7}
    pool_of("worn", pool(
        single("worn", {"processors": [{"processor_type": "minecraft:block_age", "mossiness": 0.4}, {"processor_type": "minecraft:block_rot", "integrity": 0.8}]}),
        single("worn", {"processors": [rules(rule("stone_bricks", "=", "andesite", position=near), rule("stone_bricks", "?", "diorite", position=along))]}),
        single("worn", {"processors": [
            {"processor_type": "minecraft:block_rot", "integrity": 0.5, "rottable_blocks": "#minecraft:stone_bricks"},
            {"processor_type": "minecraft:protected_blocks", "value": "#minecraft:features_cannot_replace"},
            {"processor_type": "minecraft:blackstone_replace"}, {"processor_type": "minecraft:lava_submerged_block"}]}),
        single("worn", {"processors": [{"processor_type": "minecraft:gravity", "heightmap": "OCEAN_FLOOR_WG", "offset": -1}]}),
        single("worn", "minecraft:mossify_70_percent", "terrain_matching"),
        single("worn", kind="legacy_single", override_liquid_settings="ignore_waterlogging")))
    structures["worn"] = jigsaw_structure("worn", size=1, liquid_settings="ignore_waterlogging")

    # many: palettes of which one is drawn by the place - with a jigsaw that only one of them has -, water, a list, features.
    many = (Template(5, 5, 5, "minecraft:oak_planks").put((2, 0, 2), "water", level="0").put((1, 1, 1), "oak_slab", type="bottom", waterlogged="true")
            .put((3, 1, 3), "white_wool").jigsaw((4, 1, 2), "east_up", "many", "heap", "heaps"))
    template("many", many.also(oak_planks="birch_planks", white_wool="red_wool").also(oak_planks="spruce_planks", white_wool="blue_wool"))
    template("over", Template(5, 7, 5, "minecraft:glass").put((2, 6, 2), "torch"))
    pool_of("many", pool({"weight": 1, "element": {"element_type": "minecraft:list_pool_element", "projection": "rigid", "elements": [
        single("many")["element"], single("over", kind="legacy_single")["element"]]}}))
    pool_of("heaps", pool({"weight": 1, "element": {"element_type": "minecraft:feature_pool_element", "feature": "minecraft:pile_hay", "projection": "rigid"}},
                          {"weight": 1, "element": {"element_type": "minecraft:feature_pool_element", "feature": "minecraft:pile_melon",
                                                    "projection": "terrain_matching"}}))
    structures["many"] = jigsaw_structure("many")

    # lived_in: entities, some of which are finalized as they come; one that hangs, one that rides.
    lived = (Template(7, 5, 7, "minecraft:smooth_stone")
             .entity((3.5, 1.0, 3.5), {"id": "minecraft:zombie", "Rotation": [mc.Float(90.0), mc.Float(0.0)]})
             .entity((2.5, 1.0, 2.5), {"id": "minecraft:cow"}).entity((4.5, 1.0, 2.5), {"id": "minecraft:armor_stand", "Rotation": [mc.Float(45.0), mc.Float(0.0)]})
             .entity((1.03125, 2.5, 3.5), {"id": "minecraft:item_frame", "block_pos": mc.IntArray((1, 2, 3)), "Facing": mc.Byte(5),
                                           "Item": {"id": "minecraft:clock", "count": 1}}))
    template("lived_in", lived)
    pool_of("lived_in", pool(single("lived_in")))
    structures["lived_in"] = jigsaw_structure("lived_in", size=1, start_height={
        "type": "minecraft:weighted_list", "distribution": [{"weight": 1, "data": {"absolute": 3}},
                                                            {"weight": 2, "data": {"type": "minecraft:uniform", "min_inclusive": {"absolute": 1},
                                                                                   "max_inclusive": {"absolute": 6}}}]})

    # nothing: of a size of nought not even the first piece is built.
    structures["nothing"] = jigsaw_structure("lived_in", size=0)

    # another: a start's own pool has an alias; groups of them, drawn. Under the ground, from a trapezoid's height.
    structures["another"] = {**jigsaw_structure("unknown", step="underground_structures", start_height={
        "type": "minecraft:trapezoid", "min_inclusive": {"above_bottom": 40}, "max_inclusive": {"absolute": 30}, "plateau": 5}, pool_aliases=[
            {"type": "minecraft:random_group", "groups": [
                {"weight": 1, "data": [{"type": "minecraft:direct", "alias": f"{NS}:unknown", "target": f"{NS}:halls"},
                                       {"type": "minecraft:direct", "alias": f"{NS}:rooms", "target": f"{NS}:sheds"}]},
                {"weight": 1, "data": [{"type": "minecraft:direct", "alias": f"{NS}:unknown", "target": f"{NS}:halls"},
                                       {"type": "minecraft:random", "alias": f"{NS}:rooms", "targets": [{"weight": 1, "data": f"{NS}:towers"},
                                                                                                       {"weight": 1, "data": f"{NS}:rooms"}]}]}]}],
        max_distance_from_center={"horizontal": 40, "vertical": 24}, dimension_padding={"bottom": 8, "top": 2}), }
    del structures["another"]["project_start_to_heightmap"]
    pool_of("unknown", pool(single("shed")))

    # cornered: pieces that stand only where so many corners of their box lie where a function says (CornerConstraint): the start's, those of the
    # rooms, of which the next is tried where one does not suit, and of what stands on their roofs.
    line = {"mode": "interpolate_linear", "cell_size": 4}
    out["worldgen/density_function/rough.json"] = {"type": "minecraft:noise", "noise": "minecraft:gravel", "xz_scale": 6.0, "y_scale": 6.0}
    out["worldgen/density_function/smooth.json"] = {"type": "minecraft:upscale", "input": f"{NS}:rough", "x": line, "y": {**line, "cell_size": 8}, "z": line}
    out["worldgen/density_function/high.json"] = {"type": "minecraft:gradient", "axis": "y", "from_coordinate": {"above_bottom": 0}, "to_coordinate": {"below_top": 0},
                                                  "from_value": 0, "to_value": 1}
    asks = lambda function, density, how_many, **more: {"density_function": f"{NS}:{function}", "acceptable_density": density,
                                                        "required_corners": how_many, **more}
    hall = Template(7, 5, 7, "minecraft:polished_andesite")
    for at, faces in (((6, 1, 3), "east_up"), ((0, 1, 3), "west_up"), ((3, 1, 6), "south_up"), ((3, 1, 0), "north_up")):
        hall.jigsaw(at, faces, "hall", "door", "cornered_rooms")
    template("cornered_hall", hall)
    template("cornered_shed", Template(4, 3, 4, "minecraft:tuff_bricks").jigsaw((2, 1, 0), "north_up", "door", "hall", "cornered_rooms"))
    pool_of("cornered", pool(single("cornered_hall", corner_constraint=[asks("rough", [-0.4, 9], [3, 8]), asks("high", {"min_inclusive": 0.1, "max_inclusive": 0.9}, 8)])))
    pool_of("cornered_rooms", pool(
        single("room", weight=3, corner_constraint=[asks("rough", [-0.1, 5], {"min_inclusive": 1, "max_inclusive": 3}, corners="bottom", padding=2)]),
        single("cornered_shed", weight=2, corner_constraint=[asks("smooth", [-5, 0.05], [2, 4], corners="top"), asks("rough", [-0.6, 0.6], [4, 8], padding=1)]),
        fallback=f"{NS}:sheds"))
    structures["cornered"] = jigsaw_structure("cornered", size=5)

    for i, (name, said) in enumerate(structures.items()):
        out[f"worldgen/structure/{name}.json"] = said
        out[f"worldgen/structure_set/{name}.json"] = {"structures": [{"structure": f"{NS}:{name}", "weight": 1}], "placement": {
            "type": "minecraft:random_spread", "spacing": 24, "separation": 12, "salt": 1000 + i}}
    return out


def write(path: Path) -> Path:
    jar = zipfile.ZipFile(ROOT / ".cache" / "mc" / mc.META["version"] / "server-inner.jar")
    major = json.loads(jar.read("version.json"))["pack_version"]["data_major"]
    path.mkdir(parents=True, exist_ok=True)
    (path / "pack.mcmeta").write_text(json.dumps({"pack": {"description": "structure_pack.py", "min_format": major, "max_format": major}}))
    for name, said in files().items():
        at = path / "data" / NS / name
        at.parent.mkdir(parents=True, exist_ok=True)
        at.write_bytes(said if isinstance(said, bytes) else json.dumps(said, indent=1).encode())
    return path


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    print(write(Path(sys.argv[1])))
