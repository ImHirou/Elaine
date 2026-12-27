#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A data pack of features for feature_probe.py's `pack`: what the jar's own files leave unsaid.

Every biome of the overworld has some forty placed features in common - its ores, its geode, its springs. Each of them is another here, under its
own name: the types that no biome of the overworld has, every field at another value than the jar's, state providers and rule tests one within
another, and blocks that no feature of the jar's places - which ask by their own rules whether they stay, and take their shape at the edge of a
tree from what stands beside it. What a vanilla server makes of them is what src/worldgen has to make of them.

    placed_pack.py <folder>     # writes the pack
"""
from __future__ import annotations

import json
import sys
from pathlib import Path


def state(name: str, **properties) -> dict:
    return {"id": name, "properties": {k: str(v).lower() for k, v in properties.items()}} if properties else {"id": name}


def uniform(least, most) -> dict:
    return {"type": "uniform", "min_inclusive": least, "max_inclusive": most}


def reals(least: float, most: float) -> dict:
    return {"type": "uniform", "min_inclusive": least, "max_exclusive": most}


def weighted(*entries) -> dict:
    return {"type": "weighted", "entries": [{"data": data, "weight": weight} for data, weight in entries]}


def at(x: int, y: int, z: int) -> dict:
    return {"type": "offset", "x": x, "y": y, "z": z}


def only_if(predicate: dict) -> dict:
    return {"type": "block_predicate_filter", "predicate": predicate}


def ground(count, heightmap: str = "MOTION_BLOCKING", *more) -> list:
    """So many places on the ground of a chunk."""
    return [{"type": "count", "count": count}, {"type": "in_square"}, {"type": "heightmap", "heightmap": heightmap}, {"type": "biome"}, *more]


def below(count, least: int, most: int, *more, kind: str = "uniform", **also) -> list:
    """So many places in the ground, between two heights."""
    return [{"type": "count", "count": count}, {"type": "in_square"},
            {"type": "height_range", "height": {"type": kind, "min_inclusive": {"absolute": least}, "max_inclusive": {"absolute": most}, **also}}, {"type": "biome"}, *more]


def within(placement: list) -> list:
    """...of a feature that is placed by another: only a biome's own may ask which biome it is in (BiomeFilter: "Tried to biome check an unregistered feature")."""
    return [step for step in placement if step["type"] != "biome"]


def cave(way: str = "down") -> dict:
    """From a place in a cave to its floor, or its ceiling."""
    return {"type": "environment_scan", "direction_of_search": way, "target_condition": {"type": "solid"}, "allowed_search_condition": AIR, "max_steps": 24}


AIR = {"type": "matching_block_tag", "tag": "air"}
WATER = {"type": "matching_fluids", "fluids": ["water", "flowing_water"]}
TRUE = {"type": "true"}
NOISE = {"base_octave": -2, "base_amplitude": 1.5, "octave_count": 3, "amplitude_modifiers": [1.0, 0.0, 0.7], "normalize": False}
STONES = ["stone", "deepslate", "granite", "diorite", "andesite", "tuff", "dirt", "gravel"]


def block(provider, **more) -> dict:
    return {"type": "simple_block", "to_place": provider, **more}


# Blocks no feature of the jar's places: whether each stays where it is put is its own rule's to say (world/stay.hpp). (None that asks how light it is,
# which a replay does not know: a crop. tests/unit/block_rules_test.cpp asks that.)
STRANGERS = weighted(*[(s, 1) for s in (
    state("oak_door"), state("oak_door", half="upper"), state("iron_trapdoor", open=True), state("torch"), state("wall_torch", facing="east"), state("soul_wall_torch"),
    state("redstone_torch"), state("redstone_wall_torch", facing="west"), state("lantern"), state("lantern", hanging=True), state("bell"), state("bell", attachment="ceiling"),
    state("bell", attachment="single_wall", facing="south"), state("oak_sign"), state("oak_wall_sign"), state("oak_hanging_sign"), state("oak_wall_hanging_sign"),
    state("white_banner"), state("white_wall_banner"), state("ladder", facing="south"), state("lever"), state("lever", face="ceiling"), state("stone_button", face="wall"),
    state("rail"), state("powered_rail"), state("repeater"), state("comparator"), state("redstone_wire"), state("tripwire_hook"), state("tripwire"), state("stone_pressure_plate"),
    state("heavy_weighted_pressure_plate"), state("melon_stem"), state("attached_pumpkin_stem"), state("nether_wart"),
    state("cake"), state("candle_cake"), state("white_candle", candles=3), state("scaffolding"), state("chorus_plant"), state("chorus_flower"),
    state("bamboo"), state("bamboo_sapling"), state("sugar_cane"), state("cactus"), state("cocoa", facing="north"), state("vine", south=True), state("glow_lichen", down=True),
    state("sculk_vein", north=True, down=True), state("amethyst_cluster"), state("small_amethyst_bud", facing="east"), state("pointed_dripstone"),
    state("pointed_dripstone", vertical_direction="down"), state("spore_blossom"), state("hanging_roots"), state("frogspawn"), state("lily_pad"), state("sea_pickle"),
    state("tube_coral"), state("dead_tube_coral_wall_fan"), state("seagrass"), state("tall_seagrass"), state("kelp"), state("weeping_vines"), state("twisting_vines"),
    state("cave_vines"), state("small_dripleaf"), state("big_dripleaf"), state("big_dripleaf_stem"), state("sunflower"), state("tall_grass", half="upper"), state("fire"),
    state("soul_fire"), state("snow", layers=8), state("moss_carpet"), state("pale_moss_carpet"), state("pale_hanging_moss"), state("dirt_path"), state("farmland"),
    state("piston_head"), state("bubble_column"), state("nether_portal"), state("mangrove_propagule"), state("mangrove_propagule", hanging=True, age=4), state("shelf_mushroom"))])

# What stands at the edge of a tree and takes a shape from it, or gives way (worldgen/shape.hpp, shape_rules.hpp).
FITTED = weighted((state("oak_fence"), 3), (state("cobblestone_wall"), 3), (state("glass_pane"), 3), (state("oak_stairs"), 2), (state("chest"), 1), (state("tripwire"), 1),
                  (state("chorus_plant"), 1), (state("note_block"), 1), (state("fire"), 1), (state("white_concrete_powder"), 1), (state("observer", facing="up"), 1),
                  (state("candle"), 1), (state("repeater"), 1), (state("bell"), 1), (state("copper_chest"), 2), (state("oak_fence_gate"), 1), (state("torch"), 1),
                  (state("twisting_vines_plant"), 1), (state("weeping_vines_plant"), 1), (state("cave_vines_plant", berries=True), 1), (state("glow_lichen", down=True, north=True), 1),
                  (state("redstone_wire"), 1), (state("big_dripleaf"), 1), (state("scaffolding"), 1), (state("lightning_rod", waterlogged=True), 1))


def tree(trunk_placer: dict, foliage_placer: dict, trunk=state("jungle_log"), foliage=state("jungle_leaves"), decorators=(), size=None, below_trunk=state("coarse_dirt"), **more) -> dict:
    return {"type": "tree", "trunk_placer": trunk_placer, "foliage_placer": foliage_placer, "trunk_provider": trunk, "foliage_provider": foliage, "decorators": list(decorators),
            "minimum_size": size or {"type": "two_layers_feature_size", "limit": 2, "lower_size": 1, "upper_size": 2}, "below_trunk_provider": below_trunk, **more}


def trunk(kind: str, base: int, a: int, b: int, **more) -> dict:
    return {"type": kind + "_trunk_placer", "base_height": base, "height_rand_a": a, "height_rand_b": b, **more}


def leaves(kind: str, radius, offset, **more) -> dict:
    return {"type": kind + "_foliage_placer", "radius": radius, "offset": offset, **more}


TREES = {
    "fitted": tree(trunk("straight", 3, 4, 3), leaves("blob", uniform(1, 3), uniform(0, 2), height=4), trunk=weighted((state("oak_fence"), 1), (state("cobblestone_wall"), 2), (state("jungle_log"), 4)),
                   foliage=FITTED, decorators=[{"type": "trunk_vine"}, {"type": "leave_vine", "probability": 0.6}, {"type": "cocoa", "probability": 1.0}, {"type": "beehive", "probability": 0.5}]),
    "fancy": tree(trunk("fancy", 7, 9, 5), leaves("fancy", 3, 2, height=5), ignore_vines=True, size={"type": "two_layers_feature_size", "limit": 0, "min_clipped_height": 5},
                  decorators=[{"type": "attached_to_leaves", "probability": 0.7, "exclusion_radius_xz": 2, "exclusion_radius_y": 1, "required_empty_blocks": 1, "directions": ["down", "east", "up"],
                               "block_provider": {"type": "randomized_int", "source": state("mangrove_propagule", hanging=True), "property": "age", "values": uniform(0, 4)}}]),
    "giant": tree(trunk("giant", 9, 5, 7), leaves("mega_pine", 1, 1, crown_height=uniform(5, 11)), foliage=state("spruce_leaves"), trunk=state("spruce_log"),
                  size={"type": "three_layers_feature_size", "limit": 3, "upper_limit": 4, "lower_size": 2, "middle_size": 1, "upper_size": 3},
                  decorators=[{"type": "alter_ground", "provider": {"type": "rule_based", "rules": [{"if_true": {"type": "matching_blocks", "blocks": ["grass_block"]}, "then": {
                      "type": "copy_properties", "source": state("podzol")}}, {"if_true": {"type": "solid"}, "then": state("mud")}]}}]),
    "branched": tree(trunk("upwards_branching", 4, 3, 5, extra_branch_steps=uniform(2, 6), extra_branch_length=uniform(1, 3), place_branch_per_log_probability=0.8,
                           can_grow_through=["oak_leaves", "vine", "short_grass"]),
                     leaves("random_spread", 4, 1, foliage_height=3, leaf_placement_attempts=90), trunk=state("pale_oak_log"), foliage=state("pale_oak_leaves"),
                     root_placer={"type": "mangrove_root_placer", "trunk_offset_y": uniform(2, 5), "root_provider": state("oak_fence"),
                                  "above_root_placement": {"above_root_provider": weighted((state("white_candle", candles=2), 1), (state("moss_carpet"), 1)), "above_root_placement_chance": 0.8},
                                  "mangrove_root_placement": {"can_grow_through": ["short_grass", "snow", "dirt", "sand"], "muddy_roots_in": ["dirt", "grass_block"],
                                                              "muddy_roots_provider": state("packed_mud"), "max_root_width": 6, "max_root_length": 11, "random_skew_chance": 0.5}},
                     decorators=[{"type": "pale_moss", "leaves_probability": 0.5, "trunk_probability": 0.7, "ground_probability": 1.0}, {"type": "creaking_heart", "probability": 1.0}]),
    "cherry": tree(trunk("cherry", 6, 2, 3, branch_count=uniform(1, 3), branch_horizontal_length=uniform(2, 7), branch_start_offset_from_top={"min_inclusive": -6, "max_inclusive": -2},
                         branch_end_offset_from_top=uniform(-3, 2)),
                   leaves("cherry", 5, 1, height=6, wide_bottom_layer_hole_chance=0.5, corner_hole_chance=0.4, hanging_leaves_chance=0.6, hanging_leaves_extension_chance=0.7),
                   trunk=state("cherry_log"), foliage=state("cherry_leaves"),
                   decorators=[{"type": "attached_to_logs", "probability": 0.5, "directions": ["north", "south", "up"], "block_provider": weighted((state("lever", face="wall"), 1), (state("oak_button"), 1), (state("ladder"), 1))},
                               {"type": "place_on_ground", "tries": 60, "radius": 4, "height": 2, "block_state_provider": weighted((state("torch"), 1), (state("pink_petals", flower_amount=3), 2), (state("oak_sapling"), 1))}]),
    "poplar": tree(trunk("poplar", 9, 6, 2, trunk_height_above_branches=uniform(1, 4), branch_amount=uniform(2, 4)), leaves("poplar", uniform(3, 6), 1, height=uniform(7, 10), side_hole_chance=0.5),
                   decorators=[{"type": "shelf_mushroom", "probability": 0.9}]),
    "dark": tree(trunk("dark_oak", 5, 3, 2), leaves("dark_oak", 1, 0), size={"type": "three_layers_feature_size", "limit": 1}),
    "forked": tree(trunk("forking", 6, 3, 1), leaves("acacia", 3, 1)), "bent": tree(trunk("bending", 5, 1, 3, bend_length=uniform(2, 6), min_height_for_leaves=2), leaves("bush", 2, 1, height=3)),
    "jungle": tree(trunk("mega_jungle", 12, 3, 8), leaves("jungle", 3, 1, height=3), decorators=[{"type": "leave_vine", "probability": 0.9}]),
    "spruce": tree(trunk("straight", 8, 3, 2), leaves("spruce", uniform(1, 4), uniform(1, 3), trunk_height=uniform(0, 4))),
    "pine": tree(trunk("straight", 9, 3, 0), leaves("pine", 2, 2, height=uniform(2, 6))),
}


def sapling(*more) -> dict:
    return only_if({"type": "all_of", "predicates": [{"type": "would_survive", "state": state("oak_sapling")}, {"type": "replaceable"}, *more]})


def drawn_rules() -> dict:
    """Rule tests one within another, with those that draw among them."""
    stone = {"predicate_type": "random_block_match", "block": "stone", "probability": 0.6}
    return {"predicate_type": "any_of", "rules": [{"predicate_type": "all_of", "rules": [{"predicate_type": "not", "rule": stone}, {"predicate_type": "tag_match", "tag": "base_stone_overworld"},
                                                                                        {"predicate_type": "height_match", "min_inclusive": -20, "max_inclusive": 90}]},
                                                  {"predicate_type": "random_blockstate_match", "block_state": state("deepslate", axis="y"), "probability": 0.3},
                                                  {"predicate_type": "blockstate_match", "block_state": state("dirt")}]}


BLOB = {"type": "block_blob", "state": state("gilded_blackstone"), "can_place_on": {"type": "solid"}}

# Of the placed features that all biomes of the overworld have, what each is here: its feature, and where.
PLACED = {
    # (Both in the caves: over the ground they were the ground for all that follows.)
    "lake_lava_surface": ({"type": "fill_layer", "height": 19, "state": state("tinted_glass")}, []),
    "lake_lava_underground": ({"type": "fill_layer", "height": 44, "state": state("red_stained_glass_pane")}, [{"type": "random_chance", "chance": 0.4}]),
    "amethyst_geode": ({"type": "geode", "blocks": {
        "filling_provider": state("water"), "inner_layer_provider": weighted((state("glowstone"), 1), (state("quartz_block"), 3)), "alternate_inner_layer_provider": state("sea_lantern"),
        "middle_layer_provider": state("prismarine"), "outer_layer_provider": state("dark_prismarine"), "inner_placements": [state("lantern"), state("amethyst_cluster"), state("end_rod"), state("oak_button")],
        "cannot_replace": ["bedrock", "diamond_ore"], "invalid_blocks": "#ice"}, "layers": {"filling": 1.3, "inner_layer": 2.6, "middle_layer": 3.0, "outer_layer": 5.1},
        "crack": {"generate_crack_chance": 0.5, "base_crack_size": 1.4, "crack_point_offset": 3}, "use_potential_placements_chance": 0.8, "use_alternate_layer0_chance": 0.3,
        "placements_require_layer0_alternate": False, "outer_wall_distance": uniform(3, 7), "distribution_points": uniform(2, 6), "point_offset": uniform(0, 3), "min_gen_offset": -12, "max_gen_offset": 13,
        "noise_multiplier": 0.2, "invalid_blocks_threshold": 3}, [{"type": "rarity_filter", "chance": 3}, *below(1, -40, 30)]),
    "monster_room": (block({"type": "copy_properties", "source": state("mycelium", snowy=True)}), ground(60, "WORLD_SURFACE", at(0, -1, 0), only_if({"type": "matching_blocks", "blocks": "grass_block"}))),
    "monster_room_deep": (block(STRANGERS), ground(200, "OCEAN_FLOOR")),
    "disk_clay": ({"type": "disk", "half_height": 4, "radius": {"type": "weighted_list", "distribution": [{"data": 2, "weight": 1}, {"data": uniform(3, 8), "weight": 2}]},
                   "target": {"type": "all_of", "predicates": [{"type": "solid"}, {"type": "not", "predicate": {"type": "matching_biomes", "biomes": ["desert", "plains"]}}]},
                   "state_provider": {"type": "noise_threshold", "seed": 5, "noise": NOISE, "scale": 0.08, "threshold": 0.1, "high_chance": 0.4, "default_state": state("clay"),
                                      "low_states": [state("brown_terracotta"), state("yellow_terracotta")], "high_states": [state("pumpkin")]}}, ground(1, "OCEAN_FLOOR_WG")),
    "disk_gravel": ({"type": "block_pile", "state_provider": {"type": "rotated", "state": state("furnace")}}, ground(1, "MOTION_BLOCKING_NO_LEAVES")),
    "disk_sand": ({"type": "block_column", "direction": "down", "prioritize_tip": True, "allowed_placement": {"type": "any_of", "predicates": [{"type": "replaceable"}, {"type": "matching_blocks", "blocks": STONES}]},
                   "layers": [{"height": {"type": "clamped_normal", "mean": 3.0, "deviation": 2.5, "min_inclusive": 1, "max_inclusive": 9}, "provider": state("bone_block")},
                              {"height": uniform(0, 3), "provider": state("magma_block")}]}, ground(3)),
    "ore_dirt": ({"type": "ore", "size": 40, "discard_chance_on_air_exposure": 0.5, "targets": [{"target": drawn_rules(), "state": state("raw_iron_block")},
                                                                                              {"target": {"predicate_type": "always_true"}, "state": state("raw_copper_block")}]}, below(6, -50, 100)),
    "ore_gravel": ({"type": "scattered_ore", "size": 30, "discard_chance_on_air_exposure": 0.3, "targets": [{"target": drawn_rules(), "state": state("raw_gold_block")}]},
                   below(8, -60, 80, kind="trapezoid", plateau=20)),
    "ore_granite_upper": (TREES["fitted"], ground(6, "OCEAN_FLOOR", sapling())), "ore_granite_lower": (TREES["fancy"], ground(1, "OCEAN_FLOOR", sapling())),
    "ore_diorite_upper": (TREES["giant"], ground(1, "OCEAN_FLOOR", sapling())), "ore_diorite_lower": (TREES["branched"], ground(2, "OCEAN_FLOOR", sapling())),
    "ore_andesite_upper": (TREES["cherry"], ground(2, "OCEAN_FLOOR", sapling())), "ore_andesite_lower": (TREES["poplar"], ground(1, "OCEAN_FLOOR", sapling())),
    "ore_tuff": ({"type": "huge_fungus", "valid_base_block": state("grass_block"), "stem_state": state("oak_wood"), "hat_state": state("nether_wart_block"), "decor_state": state("ochre_froglight"),
                  "replaceable_blocks": {"type": "replaceable"}, "planted": False}, ground(1)),
    "ore_coal_upper": ({"type": "huge_red_mushroom", "cap_provider": state("mushroom_stem", down=False), "stem_provider": state("basalt"), "can_place_on": {"type": "solid"}, "foliage_radius": 4},
                       [{"type": "rarity_filter", "chance": 3}, *ground(1)]),
    "ore_coal_lower": ({"type": "huge_brown_mushroom", "cap_provider": weighted((state("brown_mushroom_block"), 3), (state("honeycomb_block"), 1)), "stem_provider": state("chiseled_sandstone"),
                        "can_place_on": {"type": "matching_blocks", "blocks": ["sand", "grass_block"]}, "foliage_radius": 6}, [{"type": "rarity_filter", "chance": 4}, *ground(1)]),
    "ore_iron_upper": ({"type": "fallen_tree", "trunk_provider": state("stripped_oak_log"), "log_length": uniform(3, 12), "stump_decorators": [{"type": "trunk_vine"}],
                        "log_decorators": [{"type": "attached_to_logs", "probability": 0.6, "directions": ["up"], "block_provider": state("redstone_torch")}]}, ground(2, "OCEAN_FLOOR", sapling())),
    "ore_iron_middle": ({"type": "vegetation_patch", "replaceable": STONES, "ground_state": state("farmland", moisture=7), "vegetation_feature": {"feature": block(weighted((state("melon_stem"), 1), (state("torch"), 1), (state("stone_pressure_plate"), 1))), "placement": []},
                         "surface": "floor", "depth": uniform(1, 4), "extra_bottom_block_chance": 0.5, "vertical_range": 7, "vegetation_chance": 0.4, "xz_radius": uniform(2, 6), "extra_edge_column_chance": 0.6},
                        below(20, -55, 50, cave(), at(0, 1, 0))),
    "ore_iron_small": ({"type": "waterlogged_vegetation_patch", "replaceable": STONES, "ground_state": state("prismarine_bricks"), "vegetation_feature": {"feature": block(weighted((state("sea_pickle", pickles=3), 1), (state("tube_coral"), 1), (state("oak_fence"), 1))), "placement": []},
                        "surface": "floor", "depth": 2, "extra_bottom_block_chance": 0.1, "vertical_range": 4, "vegetation_chance": 0.5, "xz_radius": uniform(1, 5), "extra_edge_column_chance": 0.2},
                       below(12, -55, 50, cave(), at(0, 1, 0))),
    "ore_gold": ({"type": "root_system", "feature": {"feature": TREES["bent"], "placement": []}, "required_vertical_space_for_tree": 4, "level_test_distance": 3, "max_level_deviation": 5, "root_radius": 4,
                  "root_replaceable": STONES, "root_state_provider": state("rooted_dirt"), "root_placement_attempts": 40, "root_column_max_height": 90, "hanging_root_radius": 4, "hanging_roots_vertical_span": 3,
                  "hanging_root_state_provider": state("hanging_roots"), "hanging_root_placement_attempts": 60, "allowed_vertical_water_for_tree": 3, "allowed_tree_position": {"type": "replaceable"}},
                 below(4, -30, 60, cave("up"), at(0, -1, 0))),
    "ore_gold_lower": ({"type": "speleothem_cluster", "base_block": "dripstone_block", "pointed_block": "pointed_dripstone", "replaceable_blocks": STONES, "floor_to_ceiling_search_range": 20, "height": uniform(2, 7), "radius": uniform(2, 6),
                        "max_stalagmite_stalactite_height_diff": 2, "height_deviation": 4, "speleothem_block_layer_thickness": uniform(0, 3), "density": {"type": "trapezoid", "min": 0.2, "max": 1.2, "plateau": 0.3},
                        "wetness": reals(0.1, 0.9), "chance_of_speleothem_at_max_distance_from_center": 0.4, "max_distance_from_edge_affecting_chance_of_speleothem": 4, "max_distance_from_center_affecting_height_bias": 6},
                       below(8, -58, 50)),
    "ore_redstone": ({"type": "large_dripstone", "replaceable_blocks": STONES, "floor_to_ceiling_search_range": 60, "column_radius": uniform(1, 9), "height_scale": {"type": "clamped_normal", "mean": 1.0, "deviation": 0.6, "min": 0.3, "max": 3.0},
                      "max_column_radius_to_cave_height_ratio": 0.6, "stalactite_bluntness": reals(0.2, 1.6), "stalagmite_bluntness": reals(0.2, 1.2), "wind_speed": reals(0.1, 0.9), "min_radius_for_wind": 2, "min_bluntness_for_wind": 0.3},
                     below(6, -55, 60)),
    "ore_redstone_lower": ({"type": "multiface_growth", "block": "sculk_vein", "search_range": 30, "can_place_on_floor": True, "can_place_on_ceiling": True, "can_place_on_wall": True, "chance_of_spreading": 0.9, "can_be_placed_on": STONES},
                           below(30, -60, 60)),
    "ore_diamond": ({"type": "sculk_patch", "charge_count": 4, "amount_per_charge": 60, "spread_attempts": 40, "growth_rounds": 2, "spread_rounds": 2}, below(2, -50, 30, cave(), at(0, 1, 0))),
    "ore_diamond_large": ({"type": "netherrack_replace_blobs", "target": state("deepslate", axis="y"), "state": state("blackstone"), "radius": uniform(1, 6)}, below(6, -60, 0)),
    "ore_diamond_buried": ({"type": "delta_feature", "contents": state("honey_block"), "rim": state("soul_soil"), "size": uniform(2, 6), "rim_size": uniform(0, 3)}, [{"type": "count_on_every_layer", "count": 1}, {"type": "biome"}]),
    "ore_diamond_medium": ({"type": "random_neighbor_spread", "block": weighted((state("cobweb"), 2), (state("bone_block"), 5)), "accepted_neighbors": ["bone_block", "stone"], "can_replace": AIR, "attempts": 200,
                            "xz_offset": {"type": "trapezoid", "min": -5, "max": 5, "plateau": 3}, "y_offset": {"type": "biased_to_bottom", "min_inclusive": -4, "max_inclusive": 6}}, below(6, -50, 60, cave("up"), at(0, -1, 0))),
    "ore_lapis": ({"type": "single_block_pillar", "block": state("iron_chain"), "direction": "down", "chance_to_continue": 0.93, "can_replace": AIR,
                   "cap_feature": {"feature": block(state("lantern", hanging=True)), "placement": [only_if(AIR)]}}, below(20, -50, 70, cave("up"), at(0, -1, 0))),
    "ore_lapis_buried": ({"type": "stepped_column_cluster", "block": state("smooth_basalt"), "continue_through": {"type": "matching_blocks", "blocks": "smooth_basalt"}, "can_replace": {"type": "any_of", "predicates": [AIR, WATER]},
                          "cannot_place_on": ["dirt", "grass_block"], "cluster_reach": uniform(2, 6), "column_count": 20, "column_reach": uniform(0, 2), "height": uniform(2, 8)}, below(3, -55, 40, cave(), at(0, 1, 0))),
    "ore_copper": ({"type": "projected_random_patchy_square", "block": {"type": "random_block", "blocks": "#wool"}, "project_through": AIR, "size": uniform(2, 6), "max_projection_height": 6}, below(6, -55, 60, cave(), at(0, 1, 0))),
    "underwater_magma": ({"type": "template", "templates": [{"data": {"id": "desert_well/well", "rotations": ["clockwise_90", "180"]}, "weight": 2}, {"data": {"id": "desert_well/well"}, "weight": 1}]},
                         [{"type": "rarity_filter", "chance": 12}, *ground(1, "OCEAN_FLOOR"), at(-2, -1, -2)]),
    "spring_lava": ({"type": "spring_feature", "state": state("flowing_water", falling=True, level=8), "requires_block_below": False, "rock_count": 3, "hole_count": 2, "valid_blocks": STONES},
                    below(40, -50, 80)),
    "spring_water": ({"type": "iceberg", "state": state("light_blue_stained_glass")}, [{"type": "rarity_filter", "chance": 40}, {"type": "in_square"}, {"type": "biome"}]),
    "glow_lichen": ({"type": "weighted_random_selector", "features": [
        {"data": {"feature": {"type": "random_boolean_selector", "feature_true": {"feature": block(state("lightning_rod", facing="up")), "placement": [only_if({"type": "unobstructed", "offset": [0, 1, 0]})]},
                              "feature_false": {"feature": {"type": "coral_claw", "feature": {"feature": block({"type": "random_block", "blocks": "#terracotta"}), "placement": [only_if({"type": "replaceable"})]}}, "placement": []}}, "placement": []}, "weight": 3},
        {"data": {"feature": {"type": "coral_tree", "feature": {"feature": block(state("hay_block", axis="x")), "placement": [only_if({"type": "replaceable"})]}}, "placement": []}, "weight": 2},
        {"data": {"feature": {"type": "simple_random_selector", "features": "#probe:some"}, "placement": []}, "weight": 3},
        {"data": {"feature": TREES["dark"], "placement": [sapling()]}, "weight": 2}, {"data": {"feature": TREES["jungle"], "placement": [sapling()]}, "weight": 2},
        {"data": {"feature": TREES["spruce"], "placement": [sapling()]}, "weight": 2}, {"data": {"feature": TREES["pine"], "placement": [sapling()]}, "weight": 2},
        {"data": {"feature": TREES["forked"], "placement": [sapling()]}, "weight": 2}]}, ground(4, "OCEAN_FLOOR")),
    "freeze_top_layer": ({"type": "sequence", "features": [
        {"feature": {"type": "freeze_top_layer"}, "placement": []},
        {"feature": {"type": "random_selector", "features": [{"feature": "probe:spike", "chance": 0.2}, {"feature": {"feature": BLOB, "placement": []}, "chance": 0.4}],
                     "default": {"feature": {"type": "end_island"}, "placement": [{"type": "rarity_filter", "chance": 20}, at(0, 16, 0), at(0, 16, 0)]}}, "placement": within(ground(1))},
        {"feature": "probe:lake", "placement": [{"type": "rarity_filter", "chance": 8}, *within(ground(1, "WORLD_SURFACE_WG"))]}]}, []),
}

MORE = {
    "feature/lake": {"type": "lake", "fluid": weighted((state("water"), 2), (state("lava"), 1)), "barrier": state("polished_andesite"), "can_place_feature": {"type": "not", "predicate": {"type": "matching_fluids", "fluids": "#water"}},
                     "can_replace_with_air_or_fluid": {"type": "not", "predicate": {"type": "matching_blocks", "blocks": ["bedrock"]}}, "can_replace_with_barrier": {"type": "solid"}},
    "placed_feature/spike": {"feature": {"type": "spike", "state": state("blue_ice"), "can_place_on": {"type": "has_sturdy_face", "direction": "up"}, "can_replace": {"type": "any_of", "predicates": [{"type": "replaceable"}, {"type": "matching_blocks", "blocks": "#dirt"}]}}, "placement": []},
    "placed_feature/blob": {"feature": {"type": "simple_block", "to_place": "probe:mine", "schedule_tick": True}, "placement": [{"type": "cuboid", "xz_size": uniform(2, 4), "y_size": 3, "include_interior": False}, only_if({"type": "replaceable"})]},
    "placed_feature/fixed": {"feature": block(state("sponge")), "placement": [{"type": "randomly_selected", "placements": [at(3, 2, 0), {"type": "heightmap", "heightmap": "WORLD_SURFACE"}, {"type": "count", "count": 0}]}]},
    "block_state_provider/mine": {"type": "dual_noise", "variety": uniform(1, 4), "seed": 99, "noise": NOISE, "scale": 0.3, "slow_noise": {"base_octave": -4, "base_amplitude": 2.0}, "slow_scale": 0.2,
                                  "states": [state(n + "_concrete") for n in ("white", "red", "blue", "green", "yellow", "black")]},
}
TAG = {"values": ["probe:blob", "probe:fixed", "probe:spike"]}


def write(path: Path, pack_format: int) -> None:
    data = path / "data"
    files = {f"minecraft/worldgen/placed_feature/{name}.json": {"feature": feature, "placement": placement} for name, (feature, placement) in PLACED.items()}
    files |= {f"probe/worldgen/{name}.json": what for name, what in MORE.items()} | {"probe/tags/worldgen/placed_feature/some.json": TAG}
    for name, what in files.items():
        (data / name).parent.mkdir(parents=True, exist_ok=True)
        (data / name).write_text(json.dumps(what))
    (path / "pack.mcmeta").write_text(json.dumps({"pack": {"description": "feature_probe.py: features the jar has none of", "min_format": pack_format, "max_format": pack_format}}))


if __name__ == "__main__":
    write(Path(sys.argv[1]), 121)
