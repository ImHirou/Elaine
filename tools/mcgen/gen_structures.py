# SPDX-License-Identifier: GPL-3.0-or-later
"""The tables of a world's structures (src/worldgen/structure.cpp): worldgen_structures.hpp, and
worldgen_beard.hpp with worldgen_beard.bin.

Two sources, both vanilla's: the JSON under data/minecraft/worldgen/ in the jar - structure/ (what
a structure is), structure_set/ (where its starts are spread) - and structures.json of `mcgen.py
worldgen`, which says what no file says: the order of the registry (a structure's place among those
of its decoration step is what its random source is seeded with - structures of every dimension
count), the biomes a structure's tag comes to, and the sets in the order of their registry - a world
has those of them one of whose structures has a biome of the world, and a chunk tries them in that order
(the extractor checks it for each dimension).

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

import bitsets
import gen_criteria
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
PORTED_STRUCTURES: set[str] = {"buried_treasure", "swamp_hut", "jungle_pyramid", "desert_pyramid", "mineshaft", "mineshaft_mesa",
                               "igloo", "shipwreck", "shipwreck_beached", "ocean_ruin_cold", "ocean_ruin_warm",
                               "ruined_portal", "ruined_portal_desert", "ruined_portal_jungle", "ruined_portal_swamp", "ruined_portal_mountain",
                               "ruined_portal_ocean", "ruined_portal_nether", "nether_fossil", "fortress", "bastion_remnant",
                               "end_city",
                               "trail_ruins", "ancient_city", "trial_chambers", "pillager_outpost",
                               "village_plains", "village_desert", "village_savanna", "village_snowy", "village_taiga", "stronghold", "monument", "mansion",
                               *(f"abandoned_camp_{biome}" for biome in (
                                   "bamboo_jungle", "birch_forest", "cherry_grove", "dappled_forest", "flower_forest", "forest", "meadow",
                                   "old_growth_birch_forest", "old_growth_pine_taiga", "old_growth_spruce_taiga", "pale_garden", "savanna",
                                   "snowy_taiga", "sparse_jungle", "swamp", "taiga", "windswept_forest", "wooded_badlands"))}

# The loot tables the pieces name, by the constant BuiltInLootTables has for each.
PIECE_LOOT = ["BURIED_TREASURE", "JUNGLE_TEMPLE", "JUNGLE_TEMPLE_DISPENSER", "DESERT_PYRAMID", "DESERT_PYRAMID_ARCHAEOLOGY", "ABANDONED_MINESHAFT",
              "IGLOO_CHEST", "UNDERWATER_RUIN_BIG", "UNDERWATER_RUIN_SMALL", "STRONGHOLD_CORRIDOR", "STRONGHOLD_LIBRARY", "STRONGHOLD_CROSSING",
              "WOODLAND_MANSION", "NETHER_BRIDGE", "END_CITY_TREASURE"]

PORTAL_PLACEMENTS = ["on_land_surface", "partly_buried", "on_ocean_floor", "in_mountain", "underground", "in_nether"]   # RuinedPortalPiece.VerticalPlacement

# The templates the classes of the structures name in fields of their own (structures.json, "pieces": read off the
# classes by `mcgen.py worldgen`): a name of ours, the class and the field. One template, or a list of them.
PIECE_TEMPLATES = {
    "kIglooTop": ("IglooPieces", "STRUCTURE_LOCATION_IGLOO"),
    "kIglooMiddle": ("IglooPieces", "STRUCTURE_LOCATION_LADDER"),
    "kIglooBottom": ("IglooPieces", "STRUCTURE_LOCATION_LABORATORY"),
    "kShipwreckBeached": ("ShipwreckPieces", "STRUCTURE_LOCATION_BEACHED"),
    "kShipwreckOcean": ("ShipwreckPieces", "STRUCTURE_LOCATION_OCEAN"),
    "kWarmRuins": ("OceanRuinPieces", "WARM_RUINS"),
    "kRuinsBrick": ("OceanRuinPieces", "RUINS_BRICK"),
    "kRuinsCracked": ("OceanRuinPieces", "RUINS_CRACKED"),
    "kRuinsMossy": ("OceanRuinPieces", "RUINS_MOSSY"),
    "kBigRuinsBrick": ("OceanRuinPieces", "BIG_RUINS_BRICK"),
    "kBigRuinsMossy": ("OceanRuinPieces", "BIG_RUINS_MOSSY"),
    "kBigRuinsCracked": ("OceanRuinPieces", "BIG_RUINS_CRACKED"),
    "kBigWarmRuins": ("OceanRuinPieces", "BIG_WARM_RUINS"),
    "kPortals": ("RuinedPortalStructure", "STRUCTURE_LOCATION_PORTALS"),
    "kGiantPortals": ("RuinedPortalStructure", "STRUCTURE_LOCATION_GIANT_PORTALS"),
    "kNetherFossils": ("NetherFossilPieces", "FOSSILS"),
}


def piece_processors(loot: dict) -> dict[str, list]:
    """The processors the classes of the structures build for their templates, written as the game's own files
    write processors - so that they become rows as a file's would (gen_templates.py). A name of ours, the list."""
    block = lambda name: {"predicate_type": "minecraft:block_match", "block": "minecraft:" + name}
    chance = lambda name, p: {"predicate_type": "minecraft:random_block_match", "block": "minecraft:" + name, "probability": p}
    always = {"predicate_type": "minecraft:always_true"}
    becomes = lambda test, to: {"input_predicate": test, "location_predicate": always, "output_state": {"Name": "minecraft:" + to}}
    ignore = lambda *blocks: [{"processor_type": "minecraft:block_ignore", "blocks": ["minecraft:" + b for b in blocks]}]
    # OceanRuinPieces.archyRuleProcessor: of the template's sand (or gravel), five blocks at most are suspicious.
    archy = lambda candidate, to, table: [{"processor_type": "minecraft:capped", "limit": 5, "delegate": {"processor_type": "minecraft:rule", "rules": [
        {**becomes(block(candidate), to), "block_entity_modifier": {"type": "minecraft:append_loot", "loot_table": loot[table]}}]}}]
    # RuinedPortalPiece.makeSettings: the gold that is gone, what lava becomes (getLavaProcessorRule), netherrack that is magma.
    gold = becomes(chance("gold_block", 0.3), "air")
    magma = becomes(chance("netherrack", 0.07), "magma_block")
    rules = lambda *of: [{"processor_type": "minecraft:rule", "rules": list(of)}]
    return {
        "kIgnoreStructureBlock": ignore("structure_block"),               # BlockIgnoreProcessor.STRUCTURE_BLOCK
        "kIgnoreStructureAndAir": ignore("air", "structure_block"),       # BlockIgnoreProcessor.STRUCTURE_AND_AIR
        "kWarmRuinSand": archy("sand", "suspicious_sand", "OCEAN_RUIN_WARM_ARCHAEOLOGY"),
        "kColdRuinGravel": archy("gravel", "suspicious_gravel", "OCEAN_RUIN_COLD_ARCHAEOLOGY"),
        "kPortalRules": rules(gold, becomes(chance("lava", 0.2), "magma_block"), magma),
        "kPortalRulesCold": rules(gold, becomes(block("lava"), "netherrack")),
        "kPortalRulesOcean": rules(gold, becomes(block("lava"), "magma_block"), magma),
        "kPortalRulesOceanCold": rules(gold, becomes(block("lava"), "magma_block")),
        "kPortalProtected": [{"processor_type": "minecraft:protected_blocks", "value": "#minecraft:features_cannot_replace"}],
        "kLavaSubmerged": [{"processor_type": "minecraft:lava_submerged_block"}],
        "kBlackstoneReplace": [{"processor_type": "minecraft:blackstone_replace"}],   # BlackstoneReplaceProcessor.INSTANCE: a nether portal's
    }


MANSION_TEMPLATES = "minecraft:woodland_mansion/"
END_CITY_TEMPLATES = "minecraft:end_city/"


def needs(version: str) -> dict:
    """What gen_features.py is to put into its tables for the structures: templates, and lists of processors."""
    made = worldgen.load(version, "structures")
    if "pieces" not in made:
        die("gen_structures: worldgen/structures.json does not say what the pieces' classes hold - run: mcgen.py worldgen")
    templates = []
    for cls, field in PIECE_TEMPLATES.values():
        value = made["pieces"].get(cls, {}).get(field)
        if value is None:
            die(f"gen_structures: {cls} has no {field} any more: read the class")
        templates += [value] if isinstance(value, str) else value
    templates.append(MANSION_TEMPLATES + "*")   # (WoodlandMansionPieces names its templates piece by piece: all there are)
    templates.append(END_CITY_TEMPLATES + "*")   # (and EndCityPieces: all there are)
    jigsaw = [s["name"] for s in made["structures"] if s["type"] == "jigsaw" and s["name"] in PORTED_STRUCTURES]
    return {"templates": templates, "processors": piece_processors(made["loot_tables"]), "jigsaw": jigsaw}

# The block states the pieces set, by a name of our own: a block, and the properties that are not
# its default's (BlockState.setValue). src/worldgen/pieces.cpp names no state any other way.
PIECE_STATES = {
    "kAir": "air",
    "kSoulSand": "soul_sand",
    "kDriedGhast": "dried_ghast",
    "kSand": "sand",
    "kWater": "water",
    "kLava": "lava",
    "kChest": "chest",
    "kSprucePlanks": "spruce_planks",
    "kOakLog": "oak_log",
    "kOakFence": "oak_fence",
    "kPottedRedMushroom": "potted_red_mushroom",
    "kCraftingTable": "crafting_table",
    "kCauldron": "cauldron",
    "kSpruceStairsNorth": "spruce_stairs[facing=north]",
    "kSpruceStairsEast": "spruce_stairs[facing=east]",
    "kSpruceStairsWest": "spruce_stairs[facing=west]",
    "kSpruceStairsSouth": "spruce_stairs[facing=south]",
    "kSpruceStairsNorthOuterRight": "spruce_stairs[facing=north,shape=outer_right]",
    "kSpruceStairsNorthOuterLeft": "spruce_stairs[facing=north,shape=outer_left]",
    "kSpruceStairsSouthOuterLeft": "spruce_stairs[facing=south,shape=outer_left]",
    "kSpruceStairsSouthOuterRight": "spruce_stairs[facing=south,shape=outer_right]",
    "kCobblestone": "cobblestone",
    "kMossyCobblestone": "mossy_cobblestone",
    "kChiseledStoneBricks": "chiseled_stone_bricks",
    "kDispenser": "dispenser",
    "kDispenserFacingNorth": "dispenser[facing=north]",
    "kDispenserFacingWest": "dispenser[facing=west]",
    "kLeverFacingNorthFaceWall": "lever[facing=north,face=wall]",
    "kRepeaterFacingNorth": "repeater[facing=north]",
    "kStickyPistonFacingUp": "sticky_piston[facing=up]",
    "kStickyPistonFacingWest": "sticky_piston[facing=west]",
    "kVineEastTrue": "vine[east=true]",
    "kVineSouthTrue": "vine[south=true]",
    "kRedstoneWireEastSideWestSide": "redstone_wire[east=side,west=side]",
    "kRedstoneWireNorthSideSouthSide": "redstone_wire[north=side,south=side]",
    "kRedstoneWireNorthSideSouthSideEastSideWestSide": "redstone_wire[north=side,south=side,east=side,west=side]",
    "kRedstoneWireNorthSideSouthUp": "redstone_wire[north=side,south=up]",
    "kRedstoneWireNorthSideWestSide": "redstone_wire[north=side,west=side]",
    "kRedstoneWireWestSideSouthSide": "redstone_wire[west=side,south=side]",
    "kTripwireEastTrueWestTrueAttachedTrue": "tripwire[east=true,west=true,attached=true]",
    "kTripwireNorthTrueSouthTrueAttachedTrue": "tripwire[north=true,south=true,attached=true]",
    "kSandstone": "sandstone",
    "kCutSandstone": "cut_sandstone",
    "kChiseledSandstone": "chiseled_sandstone",
    "kSandstoneSlab": "sandstone_slab",
    "kSandstoneStairs": "sandstone_stairs",
    "kOrangeTerracotta": "orange_terracotta",
    "kBlueTerracotta": "blue_terracotta",
    "kStonePressurePlate": "stone_pressure_plate",
    "kTnt": "tnt",
    "kSuspiciousSand": "suspicious_sand",
    "kCobblestoneStairsFacingNorth": "cobblestone_stairs[facing=north]",
    "kSandstoneStairsFacingNorth": "sandstone_stairs[facing=north]",
    "kTripwireHookFacingNorthAttachedTrue": "tripwire_hook[facing=north,attached=true]",
    "kCobblestoneStairsFacingSouth": "cobblestone_stairs[facing=south]",
    "kSandstoneStairsFacingSouth": "sandstone_stairs[facing=south]",
    "kTripwireHookFacingSouthAttachedTrue": "tripwire_hook[facing=south,attached=true]",
    "kCobblestoneStairsFacingEast": "cobblestone_stairs[facing=east]",
    "kSandstoneStairsFacingEast": "sandstone_stairs[facing=east]",
    "kTripwireHookFacingEastAttachedTrue": "tripwire_hook[facing=east,attached=true]",
    "kCobblestoneStairsFacingWest": "cobblestone_stairs[facing=west]",
    "kSandstoneStairsFacingWest": "sandstone_stairs[facing=west]",
    "kTripwireHookFacingWestAttachedTrue": "tripwire_hook[facing=west,attached=true]",
    # Nether fortresses: a fence that joins to the sides named - north, south, west, east.
    "kNetherBricks": "nether_bricks",
    "kNetherBrickFence": "nether_brick_fence",
    "kNetherBrickFenceNs": "nether_brick_fence[north=true,south=true]",
    "kNetherBrickFenceWe": "nether_brick_fence[west=true,east=true]",
    "kNetherBrickFenceNse": "nether_brick_fence[north=true,south=true,east=true]",
    "kNetherBrickFenceNsw": "nether_brick_fence[north=true,south=true,west=true]",
    "kNetherBrickFenceW": "nether_brick_fence[west=true]",
    "kNetherBrickFenceE": "nether_brick_fence[east=true]",
    "kNetherBrickFenceNe": "nether_brick_fence[north=true,east=true]",
    "kNetherBrickFenceNw": "nether_brick_fence[north=true,west=true]",
    "kNetherBrickFenceSe": "nether_brick_fence[south=true,east=true]",
    "kNetherBrickFenceSw": "nether_brick_fence[south=true,west=true]",
    "kNetherBrickStairsNorth": "nether_brick_stairs[facing=north]",
    "kNetherBrickStairsSouth": "nether_brick_stairs[facing=south]",
    "kNetherBrickStairsEast": "nether_brick_stairs[facing=east]",
    "kNetherBrickStairsWest": "nether_brick_stairs[facing=west]",
    "kNetherWart": "nether_wart",
    # Mineshafts (MineshaftStructure.Type: the wood of a kind).
    "kCaveAir": "cave_air",
    "kCobweb": "cobweb",
    "kSpawner": "spawner",
    "kIronChain": "iron_chain",
    "kRailNorthSouth": "rail[shape=north_south]",
    "kRailEastWest": "rail[shape=east_west]",
    "kWallTorchFacingSouth": "wall_torch[facing=south]",
    "kWallTorchFacingNorth": "wall_torch[facing=north]",
    "kOakPlanks": "oak_planks",
    "kOakFenceWestTrue": "oak_fence[west=true]",
    "kOakFenceEastTrue": "oak_fence[east=true]",
    "kDarkOakLog": "dark_oak_log",
    "kDarkOakPlanks": "dark_oak_planks",
    "kDarkOakFence": "dark_oak_fence",
    "kDarkOakFenceWestTrue": "dark_oak_fence[west=true]",
    "kDarkOakFenceEastTrue": "dark_oak_fence[east=true]",
    # The structures that are made of templates.
    "kSnowBlock": "snow_block",
    "kLadder": "ladder",
    "kChestWaterlogged": "chest[waterlogged=true]",
    "kNetherrack": "netherrack",
    "kMagmaBlock": "magma_block",
    "kObsidian": "obsidian",
    "kJungleLeavesPersistent": "jungle_leaves[persistent=true]",
    "kVine": "vine",
    "kVineNorthTrue": "vine[north=true]",
    "kVineWestTrue": "vine[west=true]",
    # Strongholds.
    "kStoneBricks": "stone_bricks",
    "kCrackedStoneBricks": "cracked_stone_bricks",
    "kMossyStoneBricks": "mossy_stone_bricks",
    "kInfestedStoneBricks": "infested_stone_bricks",
    "kStoneBrickSlab": "stone_brick_slab",
    "kSmoothStoneSlab": "smooth_stone_slab",
    "kSmoothStoneSlabDouble": "smooth_stone_slab[type=double]",
    "kStoneBrickStairsFacingNorth": "stone_brick_stairs[facing=north]",
    "kWallTorchFacingEast": "wall_torch[facing=east]",
    "kWallTorchFacingWest": "wall_torch[facing=west]",
    "kTorch": "torch",
    "kBookshelf": "bookshelf",
    "kOakFenceNorthSouth": "oak_fence[north=true,south=true]",
    "kOakFenceWestEast": "oak_fence[west=true,east=true]",
    "kOakFenceNorthEast": "oak_fence[north=true,east=true]",
    "kOakFenceSouthEast": "oak_fence[south=true,east=true]",
    "kOakFenceNorthWest": "oak_fence[north=true,west=true]",
    "kOakFenceSouthWest": "oak_fence[south=true,west=true]",
    "kOakFenceAll": "oak_fence[north=true,south=true,west=true,east=true]",
    "kLadderFacingSouth": "ladder[facing=south]",
    "kLadderFacingWest": "ladder[facing=west]",
    "kIronBarsWest": "iron_bars[west=true]",
    "kIronBarsEast": "iron_bars[east=true]",
    "kIronBarsWestEast": "iron_bars[west=true,east=true]",
    "kIronBarsNorthSouth": "iron_bars[north=true,south=true]",
    "kIronBarsNorthSouthEast": "iron_bars[north=true,south=true,east=true]",
    "kOakDoor": "oak_door",
    "kOakDoorUpper": "oak_door[half=upper]",
    "kIronDoor": "iron_door",
    "kIronDoorUpper": "iron_door[half=upper]",
    "kIronDoorFacingWest": "iron_door[facing=west]",
    "kIronDoorFacingWestUpper": "iron_door[facing=west,half=upper]",
    "kStoneButtonFacingNorth": "stone_button[facing=north]",
    "kStoneButtonFacingSouth": "stone_button[facing=south]",
    "kEndPortal": "end_portal",
    # The ocean monument.
    "kPrismarine": "prismarine",
    "kPrismarineBricks": "prismarine_bricks",
    "kDarkPrismarine": "dark_prismarine",
    "kSeaLantern": "sea_lantern",
    "kGoldBlock": "gold_block",
    "kWetSponge": "wet_sponge",
    # The woodland mansion: a chest a marker asks for, by Direction's number (down and up have none).
    "kChestFacingNorth": "chest[facing=north]",
    "kChestFacingSouth": "chest[facing=south]",
    "kChestFacingWest": "chest[facing=west]",
    "kChestFacingEast": "chest[facing=east]",
    **{f"kEndPortalFrame{side.capitalize()}{'Eye' if eye else ''}": f"end_portal_frame[facing={side},eye={str(eye).lower()}]"
       for side in ("north", "south", "east", "west") for eye in (False, True)},
}
# Sets of block states a piece asks about (a tag or a list in vanilla's code): a name, the blocks.
PIECE_SETS = {
    # StructurePiece.SHAPE_CHECK_BLOCKS: what is marked to take its shape once the chunk is a chunk of the world.
    "kSetShapeCheck": ["nether_brick_fence", "torch", "wall_torch", "oak_fence", "spruce_fence", "dark_oak_fence", "pale_oak_fence", "acacia_fence",
                       "birch_fence", "jungle_fence", "ladder", "iron_bars"],
    # BuriedTreasurePiece: what a chest is buried on.
    "kSetTreasureFloor": ["sandstone", "stone", "andesite", "granite", "diorite"],
    # StructurePiece.isReplaceableByStructures, beyond air and liquids.
    "kSetReplaceablePlants": ["glow_lichen", "seagrass", "tall_seagrass"],
    # MineShaftPiece.canBeReplaced: what a mineshaft of a kind has set, and leaves as it is.
    "kSetMineshaftWood": ["oak_planks", "oak_log", "oak_fence", "iron_chain"],
    "kSetMineshaftMesaWood": ["dark_oak_planks", "dark_oak_log", "dark_oak_fence", "iron_chain"],
    # OceanRuinPiece.getHeight: #ice. RuinedPortalPiece.canBlockBeReplacedByNetherrackOrMagma: #features_cannot_replace.
    "kSetIce": "#ice",
    "kSetFeaturesCannotReplace": "#features_cannot_replace",
    # OceanMonumentPiece.FILL_KEEP: what the water a monument is filled with leaves as it is.
    "kSetMonumentKeeps": ["ice", "packed_ice", "blue_ice", "water"],
}
# Biome tags a piece asks about: a name, the tag.
PIECE_BIOMES = {
    "kMineshaftBlocking": "mineshaft_blocking",   # MineShaftPiece.isInInvalidLocation
    "kMoreFrequentDrowned": "more_frequent_drowned_spawns",   # Drowned.finalizeSpawn: where a drowned with a trident has no mount
    "kCoralNautilus": "spawns_coral_variant_zombie_nautilus",   # ...and where that mount is the coral one (zombie_nautilus_variant/warm.json)
    "kMonumentSurrounding": "required_ocean_monument_surrounding",   # OceanMonumentStructure.findGenerationPoint
    "kWaterOnMapOutlines": "water_on_map_outlines",   # MapItem.renderBiomePreviewMap: what a map nobody has been on draws as water
}


def strip(name: str) -> str:
    return name.removeprefix("minecraft:")


def full(name: str) -> str:
    return name if ":" in name else "minecraft:" + name


def cfloat(x: float) -> str:
    return struct.unpack("<f", struct.pack("<f", x))[0].hex() + "f"


def cstr(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


class StructureTables:
    def __init__(self, version: str, vanilla, jigsaw_params: dict[str, int]):
        self.vanilla = vanilla
        self.jigsaw_params = jigsaw_params
        self.made = worldgen.load(version, "structures")
        self.biome_ids = {strip(name): i for i, name in enumerate(vanilla.entries("worldgen/biome"))}  # the registry as clients are sent it
        self.structures = []   # (name, type, step, index in step, adaptation, ported, biome bits, param)
        self.ocean_ruins, self.portal_setups, self.portals = [], [], []
        self.fossil_heights = []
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
            self.structures.append((s["name"], s["type"], s["step"], place, s["terrain_adaptation"], s["name"] in PORTED_STRUCTURES, self.biomes(s["biomes"], s["name"]),
                                    self.param(s["name"], s["type"])))
        for name in PORTED_STRUCTURES:
            if name not in self.index:
                die(f"gen_structures: PORTED_STRUCTURES names {name}, which is no structure")
        self.sets, self.entries = [], []
        names = [s["name"] for s in self.made["sets"]]
        for s in self.made["sets"]:
            self.sets.append(self.set(s, names))
        self.tags = self.structure_tags()

    def structure_tags(self) -> list[tuple[str, list[int]]]:
        """The tags of the structures (TagLoader.tryBuildTag): a tag's structures in the order its file names them, a
        tag it names standing where it is named, each structure once - the order a search for the tag goes by."""
        raw = self.vanilla.tags("worldgen/structure")

        def resolve(name: str, seen: tuple = ()) -> list[int]:
            if name in seen or "minecraft:" + name not in raw:
                die(f"gen_structures: the structure tag {name} is none, or is made of itself")
            out: list[int] = []
            for v in raw["minecraft:" + name]:
                if isinstance(v, dict):
                    die(f"gen_structures: the structure tag {name} has an entry that need not be there: src/worldgen has no word for that")
                if not v.startswith("#") and strip(v) not in self.index:
                    die(f"gen_structures: the structure tag {name} names {v}, which is no structure")
                out += resolve(strip(v[1:]), seen + (name,)) if v.startswith("#") else [self.index[strip(v)]]
            return list(dict.fromkeys(out))
        return [(strip(name), resolve(strip(name))) for name in sorted(raw)]

    def param(self, name: str, kind: str) -> int:
        """What the structure's file says beyond what every structure's does (Structure::param): a number, or a row."""
        value = json.loads(self.vanilla.zip.read(f"data/minecraft/worldgen/structure/{name}.json"))
        own = {k: v for k, v in value.items() if k not in ("type", "biomes", "spawn_overrides", "step", "terrain_adaptation")}

        def fields(*wanted: str) -> None:
            if set(own) != set(wanted):
                die(f"gen_structures: {name} has the fields {sorted(own)}: src/worldgen reads {sorted(wanted)} of a {kind}")

        if kind == "jigsaw":
            return self.jigsaw_params.get(name, 0)   # (a row of jigsaw::kStructures, of one that is ported: gen_jigsaw.py)
        if kind == "mineshaft":
            fields("mineshaft_type")
            kinds = ["normal", "mesa"]   # MineshaftStructure.Type, by its ordinal
            if own["mineshaft_type"] not in kinds:
                die(f"gen_structures: {name} is a mineshaft of the kind {own['mineshaft_type']}")
            return kinds.index(own["mineshaft_type"])
        if kind == "shipwreck":
            fields("is_beached")
            return int(bool(own["is_beached"]))
        if kind == "ocean_ruin":
            fields("biome_temp", "large_probability", "cluster_probability")
            if own["biome_temp"] not in ("warm", "cold"):   # OceanRuinStructure.Type
                die(f"gen_structures: {name} is an ocean ruin of {own['biome_temp']} waters")
            self.ocean_ruins.append((own["biome_temp"] == "cold", float(own["large_probability"]), float(own["cluster_probability"])))
            return len(self.ocean_ruins) - 1
        if kind == "ruined_portal":
            fields("setups")
            first = len(self.portal_setups)
            for setup in own["setups"]:
                if set(setup) != {"placement", "air_pocket_probability", "mossiness", "overgrown", "vines", "can_be_cold", "replace_with_blackstone", "weight"} \
                        or setup["placement"] not in PORTAL_PLACEMENTS:
                    die(f"gen_structures: a setup of {name} written as {setup}")
                self.portal_setups.append((PORTAL_PLACEMENTS.index(setup["placement"]), float(setup["air_pocket_probability"]), float(setup["mossiness"]),
                                           bool(setup["overgrown"]), bool(setup["vines"]), bool(setup["can_be_cold"]), bool(setup["replace_with_blackstone"]),
                                           float(setup["weight"])))
            self.portals.append((first, len(own["setups"])))
            return len(self.portals) - 1
        if kind == "nether_fossil":
            # NetherFossilStructure.height: a HeightProvider, of which the game's one fossil has the plain kind.
            fields("height")
            height = own["height"]
            anchors = ["absolute", "above_bottom", "below_top"]   # (ft::Anchor's order)
            if strip(height.get("type", "")) != "uniform" or set(height) != {"type", "min_inclusive", "max_inclusive"} or any(
                    len(height[k]) != 1 or next(iter(height[k])) not in anchors for k in ("min_inclusive", "max_inclusive")):
                die(f"gen_structures: {name} is as high as {height}: src/worldgen reads a uniform height between two anchors")
            (min_how, low), = height["min_inclusive"].items()
            (max_how, high), = height["max_inclusive"].items()
            self.fossil_heights.append((anchors.index(min_how), low, anchors.index(max_how), high))
            return len(self.fossil_heights) - 1
        if kind == "fortress":
            fields()
        if kind == "end_city":
            fields()
        return 0

    def biome_tag(self, tag: str) -> int:
        """The biomes of a tag, as bits."""
        raw = self.vanilla.tags("worldgen/biome")
        def resolve(name: str, seen: tuple = ()) -> list[str]:
            if name in seen or "minecraft:" + name not in raw:
                die(f"gen_structures: the biome tag {name} is none, or is made of itself")
            out = []
            for v in raw["minecraft:" + name]:
                if isinstance(v, dict):
                    die(f"gen_structures: the biome tag {name} has an entry that need not be there: src/worldgen has no word for that")
                out += resolve(strip(v[1:]), seen + (name,)) if v.startswith("#") else [v]
            return out
        return self.biomes(resolve(tag), "#" + tag)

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


def spawn_overrides(vanilla, names: list[str]) -> list[dict[str, tuple[str, list]]]:
    """Structure.spawnOverrides of these structures, one after the other: {category: ("piece" or "full", what spawns there as
    the file has it)} - what comes by itself in the pieces of a start, or in the box around them all, instead of the biome's
    mobs of that category. (`vanilla`: gen.VanillaData.)"""
    out = []
    for name in names:
        overrides = json.loads(vanilla.zip.read(f"data/minecraft/worldgen/structure/{name}.json"))["spawn_overrides"]
        for category, override in overrides.items():
            if set(override) != {"bounding_box", "spawns"} or override["bounding_box"] not in ("piece", "full"):
                die(f"gen_structures: {name}: what spawns there of {category} is not what StructureSpawnOverride was: {override}")
        out.append({category: (override["bounding_box"], override["spawns"]) for category, override in overrides.items()})
    return out


def piece_state(blocks, text: str) -> int:
    """`block[property=value,...]`: the state of that block with those properties, the rest as its default has them."""
    name, _, rest = text.partition("[")
    properties = dict(pair.split("=") for pair in rest.rstrip("]").split(",")) if rest else {}
    block = blocks.blocks.get("minecraft:" + name)
    if block is None:
        die(f"gen_structures: PIECE_STATES names the block {name}, which there is none of")
    for key, value in properties.items():
        if value not in block.get("properties", {}).get(key, []):
            die(f"gen_structures: PIECE_STATES: {name} has no {key}={value}")
    return blocks.state({"id": "minecraft:" + name, "properties": properties})


def cat_draws(vanilla) -> tuple[list[int], int]:
    """What a cat that a swamp hut makes draws from the region's source for what it looks and sounds like: among
    which variants (PriorityProvider.pick of data/minecraft/cat_variant/ - the ones of the highest priority whose
    condition holds for a cat that stands in the hut, by their ids and in that order: the registry's), and among how
    many sound variants."""
    def tagged(tag: str) -> set[str]:
        path = f"data/minecraft/tags/worldgen/structure/{strip(tag)}.json"
        if path not in vanilla.names:
            die(f"gen_structures: a cat variant asks for the structures #{tag}, which is no tag")
        return {strip(v) for v in json.loads(vanilla.zip.read(path))["values"]}

    found: list[tuple[int, str]] = []   # (priority, variant) of every selector that holds in the hut
    for name in vanilla.entries("cat_variant"):
        value = json.loads(vanilla.zip.read(f"data/minecraft/cat_variant/{strip(name)}.json"))
        for selector in value["spawn_conditions"]:
            condition = selector.get("condition")
            if condition is None:
                found.append((selector["priority"], name))
            elif strip(condition["type"]) == "structure":
                structures = condition["structures"]
                names = tagged(structures[1:]) if isinstance(structures, str) and structures.startswith("#") else {strip(n) for n in ([structures] if isinstance(structures, str) else structures)}
                if "swamp_hut" in names:
                    found.append((selector["priority"], name))
            elif strip(condition["type"]) == "moon_brightness":
                found.append((selector["priority"], "?"))   # (always so in a chunk in the making - village_draws -; it decides nothing here)
            else:
                die(f"gen_structures: the cat variant {name} is conditioned on {condition['type']}: src/worldgen knows structures and the moon")
    top = max(priority for priority, _ in found)
    of_top = [name for priority, name in found if priority == top]
    if "?" in of_top:
        die("gen_structures: which variant a swamp hut's cat is goes by the moon: read what src/worldgen draws it from again (village_draws)")
    ids = vanilla.entries("cat_variant")
    return [ids.index(name) for name in of_top], len(vanilla.entries("cat_sound_variant"))


def village_draws(vanilla) -> tuple[int, int, int]:
    """What the animals of a village's templates are drawn from as they are made (Mob.finalizeSpawn of each): how many
    variants a cat can be where no structure decides it, under a full moon - which it always is in a chunk in the making: a
    WorldGenRegion's attributes are its dimension's and its biomes' (EnvironmentAttributeSystem.addStaticLayers), no clock's,
    and MOON_PHASE is its default there -; how many sound variants a cow and a pig have. A cow and a pig are of one variant a
    biome (of each priority the conditions are biomes that no two share, and one variant is for the rest), which is checked."""
    cats = 0
    for name in vanilla.entries("cat_variant"):
        selectors = json.loads(vanilla.zip.read(f"data/minecraft/cat_variant/{strip(name)}.json"))["spawn_conditions"]
        lowest = [s for s in selectors if s["priority"] == 0]
        if any(s["priority"] not in (0, 1) for s in selectors) or len(lowest) != 1:
            die(f"gen_structures: the cat variant {name} has priorities src/worldgen does not count by")
        if any(s["priority"] == 1 and strip(s["condition"]["type"]) != "structure" for s in selectors):
            die(f"gen_structures: the cat variant {name} comes first by something that is no structure")
        condition = lowest[0].get("condition")
        if condition is not None and (strip(condition["type"]) != "moon_brightness" or set(condition["range"]) != {"min"} or condition["range"]["min"] > 1.0):
            die(f"gen_structures: the cat variant {name} is conditioned on {condition}: src/worldgen knows a moon that is bright enough")
        cats += 1
    def biomes(tag: str, depth: int = 0) -> set[str]:
        path = f"data/minecraft/tags/worldgen/biome/{strip(tag)}.json"
        if depth > 8 or path not in vanilla.names:
            die(f"gen_structures: the biome tag {tag} is none, or is made of itself")
        found: set[str] = set()
        for v in json.loads(vanilla.zip.read(path))["values"]:
            if isinstance(v, dict):
                die(f"gen_structures: the biome tag {tag} has an entry that need not be there")
            found |= biomes(v[1:], depth + 1) if v.startswith("#") else {strip(v)}
        return found

    for kind in ("cow_variant", "pig_variant"):
        tags: list[set[str]] = []
        rest = 0
        for name in vanilla.entries(kind):
            selectors = json.loads(vanilla.zip.read(f"data/minecraft/{kind}/{strip(name)}.json"))["spawn_conditions"]
            if len(selectors) != 1:
                die(f"gen_structures: the {kind} {name} has {len(selectors)} conditions: src/worldgen draws among one variant a biome")
            condition = selectors[0].get("condition")
            if condition is None and selectors[0]["priority"] == 0:
                rest += 1
            elif condition is not None and selectors[0]["priority"] == 1 and strip(condition["type"]) == "biome" and str(condition["biomes"]).startswith("#"):
                tags.append(biomes(condition["biomes"][1:]))
            else:
                die(f"gen_structures: the {kind} {name} is conditioned as {selectors[0]}: src/worldgen draws among one variant a biome")
        if rest != 1 or any(a & b for i, a in enumerate(tags) for b in tags[i + 1:]):
            die(f"gen_structures: a biome can have more than one {kind}: src/worldgen draws among one")
    return cats, len(vanilla.entries("cow_sound_variant")), len(vanilla.entries("pig_sound_variant"))


def nautilus_draws(vanilla) -> None:
    """A zombie nautilus a drowned of an ocean ruin rides is one of one variant, whatever the biome
    (data/minecraft/zombie_nautilus_variant/: of each priority there is one) - which src/worldgen draws among: the warm
    one in the biomes of kCoralNautilus, else the temperate one."""
    selectors: dict[int, list] = {}
    for name in vanilla.entries("zombie_nautilus_variant"):
        for selector in json.loads(vanilla.zip.read(f"data/minecraft/zombie_nautilus_variant/{strip(name)}.json"))["spawn_conditions"]:
            selectors.setdefault(selector["priority"], []).append((strip(name), selector.get("condition")))
    coral = {"type": "minecraft:biome", "biomes": "#minecraft:" + PIECE_BIOMES["kCoralNautilus"]}
    if selectors != {0: [("temperate", None)], 1: [("warm", coral)]}:
        die(f"gen_structures: the variants of a zombie nautilus are {selectors}: src/worldgen knows a warm one of a tag, and a temperate one")


def emit_turns(hdr: str, version: str, blocks) -> dict:
    """BlockState.rotate and BlockState.mirror of every state: five states a state."""
    made = worldgen.load(version, "features")
    if "mirrors" not in made:
        die("gen_structures: worldgen/features.json has no mirrors - run: mcgen.py worldgen")
    states = 1 + max(s["id"] for b in blocks.blocks.values() for s in b["states"])
    table = [[i] * 5 for i in range(states)]
    for state, quarter, half, three in made["rotations"]:
        table[state][0:3] = [quarter, half, three]
    for state, left_right, front_back in made["mirrors"]:
        table[state][3:5] = [left_right, front_back]
    for row in table:
        if not all(0 <= to < states for to in row):
            die("gen_structures: a state turns into one there is none of")
    blob = b"".join(struct.pack("<5H", *row) for row in table)
    header = hdr + f"""
// BlockState.rotate and BlockState.mirror of every block state (mcgen.py worldgen): what a state
// becomes turned clockwise a quarter, a half and three quarters, and mirrored left for right
// (Mirror.LEFT_RIGHT: north and south change places) and front for back. Included by
// src/worldgen/pieces.cpp only.

#include "base/types.hpp"

namespace proto::gen::worldgen::structure {{

inline constexpr u32 kTurnStates = {states};
enum Turn : u32 {{ kClockwise90, kClockwise180, kCounterclockwise90, kMirrorLeftRight, kMirrorFrontBack, kTurns }};
alignas(2) inline constexpr unsigned char kTurnBytes[] = {{
#embed "worldgen_turns.bin"
}};

}}  // namespace proto::gen::worldgen::structure
"""
    return {"worldgen_turns.hpp": header, "worldgen_turns.bin": blob}


def emit(hdr: str, version: str, vanilla, blocks, template_ids: dict[str, int], jigsaw_params: dict[str, int]) -> dict:
    t = StructureTables(version, vanilla, jigsaw_params)
    beard = vdir(version) / "worldgen" / "beard.bin"
    if not beard.exists() or beard.stat().st_size != 24 * 24 * 24 * 4:
        die("gen_structures: worldgen/beard.bin is missing or not Beardifier's kernel of 24 x 24 x 24 floats - run: mcgen.py worldgen")
    sets = bitsets.Words("kBiomeWords")
    out = [hdr, f"""
// A world's structures: what there is, in the order of vanilla's registry, and how the starts of
// each set are spread. Made of the jar's data/minecraft/worldgen/{{structure,structure_set}}/ and
// of structures.json (mcgen.py worldgen): tools/mcgen/gen_structures.py. Included by
// src/worldgen/structure.cpp only.

#include <string_view>

#include "base/bits.hpp"
#include "base/types.hpp"

namespace proto::gen::worldgen::structure {{

enum class Type : u8 {{ {", ".join(TYPES.values())} }};  // StructureType
enum class Adaptation : u8 {{ kNone, kBury, kBeardThin, kBeardBox, kEncapsulate }};  // TerrainAdjustment

struct Structure {{
    std::string_view name;
    Type type;
    u8 step;    // GenerationStep.Decoration
    u16 index;  // its place among the structures of its step, of every dimension: what its random source is seeded with
    Adaptation adaptation;
    bool ported;    // src/worldgen makes it; one that is not never starts
    base::BitView biomes;  // where it may start
    // What its file says beyond that, by its type: a mineshaft's kind (MineshaftStructure.Type), whether a
    // shipwreck is beached, an ocean ruin's row of kOceanRuins, a ruined portal's of kPortals, a jigsaw
    // structure's of jigsaw::kStructures.
    u16 param;
}};

// The sets of biomes below: each of so many words from its place on.
""", "", f"""
inline constexpr u32 kStructureCount = {len(t.structures)};
inline constexpr Structure kStructures[kStructureCount] = {{
"""]
    sets_at = 2
    for name, kind, step, place, adaptation, ported, biomes, param in t.structures:
        out.append(f"    {{{cstr(full(name))}, Type::{TYPES[kind]}, {step}, {place}, Adaptation::{['kNone', 'kBury', 'kBeardThin', 'kBeardBox', 'kEncapsulate'][ADAPTATIONS.index(adaptation)]}, "
                   f"{'true' if ported else 'false'}, {sets.view(biomes)}, {param}}},\n")
    out.append("};\n\nnamespace id {\n")
    for i, (name, *_) in enumerate(t.structures):
        out.append(f"inline constexpr u32 k{''.join(part.capitalize() for part in name.split('_'))} = {i};\n")
    # (NaturalSpawner.isInNetherFortressBounds: on a fortress's bricks the box around all of it is asked too.)
    asked = gen_criteria.structures_asked(version)
    if unknown := asked - {s[0] for s in t.structures}:
        die(f"gen_structures: an advancement asks for the structures {sorted(unknown)}, which there are none of")
    boxes = [sum({1 if box == "piece" else 2 for box, _ in overrides.values()}) | (2 if name == "fortress" else 0) | (4 if name in asked else 0)
             for name, overrides in zip((s[0] for s in t.structures), spawn_overrides(vanilla, [s[0] for s in t.structures]))]
    out.append(f"""}}  // namespace id

// Which boxes of a start are asked about when its chunks have long been made: by whoever spawns mobs (Structure.spawnOverrides,
// NaturalSpawner.isInNetherFortressBounds; proto::gen::spawning::kOverrides says what spawns there) - its pieces', and the one
// around them all -, and by the advancements that are for being in it (LocationPredicate.structures) - its pieces' (kAskedPieces).
// A chunk keeps these (worldgen/spawn_boxes.hpp), and of a structure with none of them nothing.
inline constexpr u8 kSpawnPieces = 1, kSpawnWhole = 2, kAskedPieces = 4;
inline constexpr u8 kSpawnBoxes[kStructureCount] = {{{", ".join(map(str, boxes))}}};

// The structures of each decoration step, in the order a decoration places them.
inline constexpr u16 kStepFirst[{len(STEPS) + 1}] = {{""")
    by_step = [[i for i, s in enumerate(t.structures) if s[2] == step] for step in range(len(STEPS))]
    first = 0
    for of in by_step:
        out.append(f"{first}, ")
        first += len(of)
    out.append(f"{first}}};\ninline constexpr u16 kStepStructures[{first}] = {{{', '.join(str(i) for of in by_step for i in of)}}};\n")
    out.append(f"""
// A structure set (StructureSet): the structures one start is drawn from, and where the starts
// are. Spread at random (RandomSpreadStructurePlacement): one chunk in every square of `spacing`
// chunks, `separation` from the square's far edges at least. Or in rings around the origin
// (ConcentricRingsStructurePlacement): `spacing` is its distance, `separation` its spread. Or in the chunk where a player of
// this seed begins, and in no other (DimensionOriginStructurePlacement, which no set of the game has).
enum class Placed : u8 {{ kSpread, kRings, kOrigin }};
enum class Spread : u8 {{ kLinear, kTriangular }};  // RandomSpreadType
enum class Reduction : u8 {{ kDefault, kLegacyType1, kLegacyType2, kLegacyType3 }};  // FrequencyReductionMethod
struct Entry {{
    u16 structure, weight;
}};
struct Set {{
    std::string_view name;
    Placed placed;
    i32 spacing, separation;
    Spread spread;
    i32 salt;
    float frequency;  // 1: every chunk the spread picks; less: thinned out by `reduction`
    Reduction reduction;
    i16 exclusion_set;  // not within `exclusion_chunks` of a chunk the spread of that set picks; -1: no such set
    i32 exclusion_chunks;
    i32 locate[3];  // StructurePlacement.locateOffset
    i32 count;      // rings: how many
    base::BitView preferred;  // rings: the biomes a start moves to if one is near
    u16 first, entries;  // kEntries
}};

// The sets of a world of the overworld, in the order a chunk tries them (ChunkGeneratorStructureState.possibleStructureSets).
// (A data pack's come between them, by their names: kSetOrder says which comes after which.)
inline constexpr u32 kSetCount = {len(t.sets)};
inline constexpr Set kSets[kSetCount] = {{
""")
    for name, rings, spacing, separation, spread, salt, frequency, reduction, zone, zone_chunks, locate, count, preferred, first, n in t.sets:
        out.append(f"    {{{cstr(full(name))}, Placed::{'kRings' if rings else 'kSpread'}, {spacing}, {separation}, Spread::{SPREADS[spread]}, {salt}, {cfloat(frequency)}, "
                   f"Reduction::{REDUCTIONS[reduction]}, {zone}, {zone_chunks}, {{{locate[0]}, {locate[1]}, {locate[2]}}}, {count}, {sets.view(preferred)}, {first}, {n}}},\n")
    out.append(f"}};\ninline constexpr Entry kEntries[{len(t.entries)}] = {{\n")
    for structure, weight in t.entries:
        out.append(f"    {{{structure}, {weight}}},  // {t.structures[structure][0]}\n")
    out.append(f"}};\ninline constexpr u16 kSetOrder[kSetCount] = {{{', '.join(map(str, range(len(t.sets))))}}};\n")
    members = [i for _, of in t.tags for i in of]
    out.append(f"""
// The tags of the structures (data/minecraft/tags/worldgen/structure): what "#village" stands for
// where a structure is asked for by name. A tag's structures are in the order a search takes them.
struct Tag {{
    std::string_view name;
    u16 first, count;  // kTagStructures
}};
inline constexpr u32 kTagCount = {len(t.tags)};
inline constexpr Tag kTags[kTagCount] = {{
""")
    first = 0
    for name, of in t.tags:
        out.append(f"    {{{cstr(full(name))}, {first}, {len(of)}}},\n")
        first += len(of)
    out.append(f"}};\ninline constexpr u16 kTagStructures[{len(members)}] = {{{', '.join(map(str, members))}}};\n")
    # Piece types, loot tables, states.
    types = t.made["piece_types"]
    if any(not p.get("constant") for p in types) or len(types) > 255:
        die("gen_structures: a type of structure piece without a constant in StructurePieceType, or more than a byte counts")
    camel = lambda constant: "".join(part.capitalize() for part in constant.lower().split("_"))
    out.append("\n// StructurePieceType, in the order of its registry, and the id a saved piece carries.\nenum class PieceType : u8 {\n")
    for p in types:
        out.append(f"    k{camel(p['constant'])},  // {p['id']}\n")
    out.append(f"}};\ninline constexpr std::string_view kPieceIds[{len(types)}] = {{\n")
    out.append("".join(f"    {cstr(p['id'])},\n" for p in types))
    out.append("};\n\n// The loot tables the pieces name (BuiltInLootTables).\nnamespace loot {\n")
    for constant in PIECE_LOOT:
        if constant not in t.made["loot_tables"]:
            die(f"gen_structures: PIECE_LOOT names {constant}, which BuiltInLootTables does not have")
        out.append(f"inline constexpr std::string_view k{camel(constant)} = {cstr(t.made['loot_tables'][constant])};\n")
    out.append("}  // namespace loot\n\n// The block states the pieces set.\nnamespace ps {\n")
    for name, text in PIECE_STATES.items():
        out.append(f"inline constexpr u16 {name} = {piece_state(blocks, text)};  // {text}\n")
    out.append("}  // namespace ps\n\n// Sets of block states the pieces ask about: a bit a state.\n")
    states = 1 + max(s["id"] for b in blocks.blocks.values() for s in b["states"])
    block_tags = vanilla.tags("block")

    def tagged(tag: str, seen: tuple = ()) -> list[str]:
        if tag in seen or "minecraft:" + tag not in block_tags:
            die(f"gen_structures: the block tag {tag} is none, or is made of itself")
        found = []
        for v in block_tags["minecraft:" + tag]:
            if isinstance(v, dict):
                die(f"gen_structures: the block tag {tag} has an entry that need not be there")
            found += tagged(strip(v[1:]), seen + (tag,)) if v.startswith("#") else [strip(v)]
        return found

    for name, names in PIECE_SETS.items():
        bits = [0] * ((states + 63) // 64)
        for block in (tagged(names[1:]) if isinstance(names, str) else names):
            if "minecraft:" + block not in blocks.blocks:
                die(f"gen_structures: {name} names the block {block}, which there is none of")
            for state in blocks.blocks["minecraft:" + block]["states"]:
                bits[state["id"] >> 6] |= 1 << (state["id"] & 63)
        out.append(f"inline constexpr u64 {name}[{len(bits)}] = {{{', '.join(f'0x{w:x}ull' for w in bits)}}};\n")
    out.append("\n// Biome tags the pieces ask about: a bit a biome.\n")
    for name, tag in PIECE_BIOMES.items():
        words = bitsets.words_of(t.biome_tag(tag)) or ["0"]
        out.append(f"inline constexpr u64 {name}[{len(words)}] = {{{', '.join(words)}}};  // #{tag}\n")
    # The structures that are made of templates.
    held = t.made["pieces"]
    tid = lambda name: template_ids[name if ":" in name else "minecraft:" + name]
    out.append("\n// The templates the structures' classes name (tpl::kTemplates).\nnamespace templates {\n")
    for name, (cls, field) in PIECE_TEMPLATES.items():
        value = held[cls][field]
        if isinstance(value, str):
            out.append(f"inline constexpr u16 {name} = {tid(value)};  // {strip(value)}\n")
        else:
            out.append(f"inline constexpr u16 {name}[{len(value)}] = {{{', '.join(str(tid(v)) for v in value)}}};\n")
    out.append("}  // namespace templates\n")
    mansion = sorted((name[len(MANSION_TEMPLATES):], at) for name, at in template_ids.items() if name.startswith(MANSION_TEMPLATES))
    if len(mansion) < 60:
        die("gen_structures: the templates of the woodland mansion are not in the tables")
    out.append(f"""
// The templates of the woodland mansion, by the name WoodlandMansionPieces puts together for one.
struct MansionTemplate {{
    std::string_view name;
    u16 id;
}};
inline constexpr MansionTemplate kMansionTemplates[{len(mansion)}] = {{
""" + "".join(f"    {{{cstr(name)}, {at}}},\n" for name, at in mansion) + "};\n")
    city = sorted((name[len(END_CITY_TEMPLATES):], at) for name, at in template_ids.items() if name.startswith(END_CITY_TEMPLATES))
    if len(city) < 19:
        die("gen_structures: the templates of the end city are not in the tables")
    out.append(f"""
// The templates of the end city, by the name EndCityPieces gives each (MansionTemplate's kind of row).
inline constexpr MansionTemplate kEndCityTemplates[{len(city)}] = {{
""" + "".join(f"    {{{cstr(name)}, {at}}},\n" for name, at in city) + "};\n")
    igloo = held["IglooPieces"]
    parts = [igloo["STRUCTURE_LOCATION_IGLOO"], igloo["STRUCTURE_LOCATION_LADDER"], igloo["STRUCTURE_LOCATION_LABORATORY"]]
    triple = lambda v: "{" + ", ".join(map(str, v)) + "}"
    out.append(f"""
// IglooPieces: the pivot each of its three templates - the igloo, the ladder, the laboratory - is
// turned about, and where each lies from the igloo's place.
inline constexpr i32 kIglooPivots[3][3] = {{{", ".join(triple(igloo["PIVOTS"][p]) for p in parts)}}};
inline constexpr i32 kIglooOffsets[3][3] = {{{", ".join(triple(igloo["OFFSETS"][p]) for p in parts)}}};
// ShipwreckPieces: the pivot, and the loot a marker in a wreck names for the chest under it.
inline constexpr i32 kShipwreckPivot[3] = {triple(held["ShipwreckPieces"]["PIVOT"])};
struct MarkerLoot {{
    std::string_view marker, loot;
}};
inline constexpr MarkerLoot kShipwreckLoot[{len(held["ShipwreckPieces"]["MARKERS_TO_LOOT"])}] = {{
""")
    out += [f"    {{{cstr(marker)}, {cstr(loot)}}},\n" for marker, loot in sorted(held["ShipwreckPieces"]["MARKERS_TO_LOOT"].items())]
    out.append(f"""}};
// OceanRuinStructure, by Structure::param.
struct OceanRuin {{
    bool cold;  // OceanRuinStructure.Type
    float large_probability, cluster_probability;
}};
inline constexpr OceanRuin kOceanRuins[{max(1, len(t.ocean_ruins))}] = {{{", ".join(f"{{{str(cold).lower()}, {cfloat(large)}, {cfloat(cluster)}}}" for cold, large, cluster in t.ocean_ruins)}}};
// NetherFossilStructure, by Structure::param: the height it looks down from - uniform between two anchors
// (their kinds as ft::Anchor has them), or, where `height` is not 0, feature::kHeights[height - 1].
struct FossilHeight {{
    u8 min_anchor;
    i32 min;
    u8 max_anchor;
    i32 max;
    u16 height = 0;
}};
inline constexpr FossilHeight kFossilHeights[{max(1, len(t.fossil_heights))}] = {{{", ".join("{" + ", ".join(map(str, row)) + "}" for row in t.fossil_heights)}}};
// RuinedPortalStructure, by Structure::param: its setups, kPortalSetups[first .. first + count), of
// which one is drawn by weight.
enum class PortalPlacement : u8 {{ kOnLandSurface, kPartlyBuried, kOnOceanFloor, kInMountain, kUnderground, kInNether }};  // RuinedPortalPiece.VerticalPlacement
struct PortalSetup {{
    PortalPlacement placement;
    float air_pocket_probability, mossiness;
    bool overgrown, vines, can_be_cold, replace_with_blackstone;
    float weight;
}};
struct Portal {{
    u16 first, count;
}};
inline constexpr PortalSetup kPortalSetups[{max(1, len(t.portal_setups))}] = {{
""")
    for placement, air, moss, overgrown, vines, cold, blackstone, weight in t.portal_setups:
        out.append(f"    {{static_cast<PortalPlacement>({placement}), {cfloat(air)}, {cfloat(moss)}, {str(overgrown).lower()}, {str(vines).lower()}, {str(cold).lower()}, "
                   f"{str(blackstone).lower()}, {cfloat(weight)}}},  // {PORTAL_PLACEMENTS[placement]}\n")
    out.append(f"}};\ninline constexpr Portal kPortals[{max(1, len(t.portals))}] = {{{', '.join(f'{{{a}, {b}}}' for a, b in t.portals)}}};\n")
    out.append(f"inline constexpr std::string_view kPortalPlacementNames[{len(PORTAL_PLACEMENTS)}] = {{{', '.join(cstr(n) for n in PORTAL_PLACEMENTS)}}};\n")
    nautilus_draws(vanilla)
    out.append(f"// RuinedPortalStructure.PROBABILITY_OF_GIANT_PORTAL\ninline constexpr float kGiantPortalChance = {cfloat(held['RuinedPortalStructure']['PROBABILITY_OF_GIANT_PORTAL'])};\n")
    hut_cats, sounds = cat_draws(vanilla)
    out.append(f"""
// What the cat of a swamp hut is drawn from, by the region's source: so many variants a cat that
// stands in the hut can be (data/minecraft/cat_variant/: the ones of the highest priority there),
// and so many sound variants.
inline constexpr i32 kHutCatVariants = {len(hut_cats)}, kCatSoundVariants = {sounds};
inline constexpr u8 kHutCats[kHutCatVariants] = {{{", ".join(map(str, hut_cats))}}};  // ...which, by their ids (cat_variant)
""")
    cats, cow_sounds, pig_sounds = village_draws(vanilla)
    out.append(f"""
// The same of the animals that stand in a village's templates: the variants of a cat that no
// structure decides, under a full moon (it is always full to a chunk in the making: a WorldGenRegion's
// attributes are no clock's); the sound variants of a cow and of a pig. (A cow and a pig are of one variant a biome.)
inline constexpr i32 kVillageCatVariants = {cats}, kCowSoundVariants = {cow_sounds}, kPigSoundVariants = {pig_sounds};
""")
    out.append("""
}  // namespace proto::gen::worldgen::structure
""")
    out[sets_at] = sets.table()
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
            **emit_turns(hdr, version, blocks),
            "_stats": {"structures": len(t.structures), "structures_ported": len(PORTED_STRUCTURES), "structure_sets": len(t.sets)}}
