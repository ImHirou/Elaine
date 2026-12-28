# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen code generation, the game-data half: what blocks and items *do*, as far as the server
simulates it. Called from gen.py; everything here reads the jar's data pack and the caches of
`mcgen.py reports` / `gamedata`, and runs nothing.

Emitted:
  recipes.hpp         crafting (shaped, shapeless, transmute) and cooking recipes, ingredients as
                      item lists, results; include from one .cpp
  update_recipes.bin  the play `update_recipes` packet body: the recipe property sets a client needs
  static_ids.hpp      ids of static registries the server names: menus, block entity types, and the
                      sounds and particles it sends

and, for gen.py's block and item tables: what an explosion leaves of a block, fuel burn times,
crafting remainders, the ported block classes.

Every rule is written against one shape of the data and stops (`die`) on anything else: a loot
table or a recipe the reduction does not understand must not turn into a wrong table silently.
"""
from __future__ import annotations

import json
import re
import struct

import gen_tags

from mcgen import die

# ----------------------------------------------------------------------------- ported block classes

# Block classes whose behaviour the server implements, by the class name of the block itself:
#   kind      proto::gen::block_kind constant the server dispatches on
#   place     placement kind (gen.py BLOCK_FLAGS): how BlockItem.place picks the state
#   hooks     every BlockBehaviour / Block method the class chain overrides, as gamedata lists
#             them. The port was written against exactly this set: a hook that appears or
#             disappears in a new version means the class has to be read again.
#   item      (optional) the class of the item that places it, when that is not plain BlockItem - a
#             tuple of classes where the blocks of one class have items of several
_WEATHERS = {"isRandomlyTicking", "randomTick"}
_SLAB = {"canBeReplaced(BlockState,BlockPlaceContext)", "getFluidState", "getShape", "isPathfindable", "updateShape",
         "useShapeForLightOcclusion", "createBlockStateDefinition", "getStateForPlacement"}
_STAIRS = {"getFluidState", "getShape", "isPathfindable", "mirror", "rotate", "updateShape", "useShapeForLightOcclusion",
           "createBlockStateDefinition", "getExplosionResistance", "getStateForPlacement"}
_CROSS = {"getCollisionShape", "getFluidState", "getShape", "getVisualShape", "isPathfindable", "mirror", "propagatesSkylightDown",
          "rotate", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}  # CrossCollisionBlock and what both add
_CHAIN = {"getFluidState", "getShape", "isPathfindable", "rotate", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}
_LANTERN = {"canSurvive", "getFluidState", "getShape", "isPathfindable", "updateShape", "createBlockStateDefinition",
            "getStateForPlacement"}
_GRATE = {"getFluidState", "getShadeBrightness", "getVisualShape", "propagatesSkylightDown", "skipRendering", "updateShape",
          "createBlockStateDefinition", "getStateForPlacement"}
_CHEST = {"affectNeighborsAfterRemoval", "getAnalogOutputSignal", "getFluidState", "getMenuProvider", "getShape",
          "hasAnalogOutputSignal", "isPathfindable", "mirror", "rotate", "tick", "triggerEvent", "updateShape",
          "useWithoutItem", "createBlockStateDefinition", "getStateForPlacement"}
_FURNACE = {"affectNeighborsAfterRemoval", "getAnalogOutputSignal", "getMenuProvider", "hasAnalogOutputSignal", "mirror",
            "rotate", "triggerEvent", "useWithoutItem", "animateTick", "createBlockStateDefinition", "getStateForPlacement"}
_PLANT = {"canSurvive", "isPathfindable", "propagatesSkylightDown", "updateShape"}  # VegetationBlock
_SEGMENTS = _PLANT | {"canBeReplaced(BlockState,BlockPlaceContext)", "getShape", "mirror", "rotate",
                      "createBlockStateDefinition", "getStateForPlacement"}
_SIGN = {"canSurvive", "getFluidState", "getMenuProvider", "getShape", "mirror", "rotate", "triggerEvent", "updateShape",
         "useItemOn", "useWithoutItem", "createBlockStateDefinition", "getStateForPlacement", "isPossibleToRespawnInThis",
         "setPlacedBy"}
# What opens: a state from how it is placed, a click, a signal, a burst of wind (server/blocks/openables.cpp).
_GATE = {"getBlockSupportShape", "getCollisionShape", "getOcclusionShape", "getShape", "isPathfindable", "mirror",
         "neighborChanged", "onExplosionHit", "rotate", "updateShape", "useWithoutItem", "createBlockStateDefinition",
         "getStateForPlacement"}
# (getFellFromLocation, of a trapdoor, a ladder, vines and scaffolding: what somebody who falls off it is said to have fallen off: FallLocation in
# server/entities/damage.cpp.)
_TRAPDOOR = {"getFellFromLocation", "getFluidState", "getShape", "isPathfindable", "mirror", "neighborChanged", "onExplosionHit", "rotate",
             "updateShape", "useWithoutItem", "createBlockStateDefinition", "getStateForPlacement"}
_DOOR = {"canSurvive", "getSeed", "getShape", "isPathfindable", "mirror", "neighborChanged", "onExplosionHit", "rotate",
         "updateShape", "useWithoutItem", "createBlockStateDefinition", "getStateForPlacement", "playerWillDestroy",
         "setPlacedBy"}
# DoublePlantBlock: a plant of two blocks, each half gone with the other (server/blocks/double_plants.cpp).
_DOUBLE_PLANT = {"canSurvive", "getSeed", "isPathfindable", "propagatesSkylightDown", "updateShape",
                 "createBlockStateDefinition", "getStateForPlacement", "playerDestroy", "playerWillDestroy", "setPlacedBy"}
# AbstractBedBlock: two blocks side by side, the foot where it is placed and the head beyond it
# (server/blocks/beds.cpp). getSeed is the client's, isPathfindable a mob's.
_BED = {"getSeed", "getShape", "isPathfindable", "mirror", "rotate", "updateShape", "useWithoutItem",
        "createBlockStateDefinition", "getStateForPlacement", "playerWillDestroy", "setPlacedBy"}
# CropBlock: a plant on farmland that grows by its random tick (server/blocks/crops.cpp). entityInside is a
# ravager's (gen_physics.PORTED_ENTITY_HOOKS), getCloneItemStack the seed - which is the block's item.
_CROP = _PLANT | {"entityInside", "getCloneItemStack", "getShape", "isRandomlyTicking", "randomTick", "createBlockStateDefinition"}
_GROW_HEAD = {"canSurvive", "createBlockStateDefinition", "getShape", "getStateForPlacement", "isRandomlyTicking", "randomTick",
              "tick", "updateShape"}
_GROW_BODY = {"canBeReplaced(BlockState,BlockPlaceContext)", "canSurvive", "getCloneItemStack", "getShape", "getStateForPlacement",
              "tick", "updateShape"}
# BaseCoralPlantTypeBlock: wet where it is placed in water, on a whole face; the living die out of water.
_CORAL = {"canSurvive", "getFluidState", "getShape", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}
_CORAL_WALL = _CORAL | {"mirror", "rotate"}
_CORAL_ALIVE = {"onPlace", "tick"}
# AbstractSkullBlock under SkullBlock / WallSkullBlock, AbstractBannerBlock under BannerBlock / WallBannerBlock.
_SKULL = {"getCollisionShape", "getMenuProvider", "getShape", "isPathfindable", "mirror", "neighborChanged", "rotate",
          "triggerEvent", "createBlockStateDefinition", "getStateForPlacement"}
_WALL_SKULL = _SKULL - {"getCollisionShape"}
_BANNER = {"canSurvive", "getCloneItemStack", "getMenuProvider", "getShape", "mirror", "rotate", "triggerEvent", "updateShape",
           "createBlockStateDefinition", "getStateForPlacement", "isPossibleToRespawnInThis"}
_HEAD_ITEMS = ("StandingAndWallBlockItem", "PlayerHeadItem")
_LEAVES = {"getBlockSupportShape", "getFluidState", "getLightDampening", "isRandomlyTicking", "randomTick", "skipRendering",
           "tick", "updateShape", "animateTick", "createBlockStateDefinition", "getStateForPlacement"}
# CopperGolemStatueBlock: a block entity that holds what its item had (a name), turned to who places it, in one
# of four poses - the next at a click.
_STATUE = {"affectNeighborsAfterRemoval", "getAnalogOutputSignal", "getCloneItemStack", "getFluidState", "getMenuProvider",
           "getShape", "hasAnalogOutputSignal", "isPathfindable", "mirror", "rotate", "shouldChangedStateKeepBlockEntity",
           "triggerEvent", "updateShape", "useItemOn", "createBlockStateDefinition", "getStateForPlacement"}
_SENSOR = {
    "affectNeighborsAfterRemoval", "getAnalogOutputSignal", "getDirectSignal", "getFluidState", "getMenuProvider", "getShape",
    "hasAnalogOutputSignal", "isPathfindable", "isSignalSource", "onPlace", "ownSignal", "spawnAfterBreak", "tick", "triggerEvent",
    "updateShape", "useShapeForLightOcclusion", "animateTick", "createBlockStateDefinition", "getStateForPlacement", "stepOn"}
PORTED_BLOCKS = {
    "ChestBlock": ("kChest", "kPlaceChest", _CHEST),
    # A copper chest joins any other copper chest, and the pair is then of one block: the less
    # weathered of the two. The unwaxed ones weather (the left half, and the right one after it).
    "CopperChestBlock": ("kChest", "kPlaceChest", _CHEST | {"shouldChangedStateKeepBlockEntity"}),
    "WeatheringCopperChestBlock": ("kChest", "kPlaceChest", _CHEST | {"shouldChangedStateKeepBlockEntity"} | _WEATHERS),
    # One block entity (AbstractFurnaceBlockEntity) for the three: which recipes it cooks, and
    # how fast its fuel burns, goes by its block entity type.
    "FurnaceBlock": ("kFurnace", "kPlaceFacing", _FURNACE),
    "SmokerBlock": ("kFurnace", "kPlaceFacing", _FURNACE),
    "BlastFurnaceBlock": ("kFurnace", "kPlaceFacing", _FURNACE),
    # A chest's 27 stacks behind a ChestMenu; `open` instead of a lid.
    "BarrelBlock": ("kBarrel", "kPlaceBarrel", {
        "affectNeighborsAfterRemoval", "getAnalogOutputSignal", "getMenuProvider", "hasAnalogOutputSignal", "mirror",
        "rotate", "tick", "triggerEvent", "useWithoutItem", "createBlockStateDefinition", "getStateForPlacement"}),
    "CraftingTableBlock": ("kCraftingTable", "kPlaceDefault", {"getMenuProvider", "useWithoutItem"}),
    # The menus without a block entity (server/blocks/stations.cpp): a click opens the menu, and that is all the block does.
    # A grindstone is placed as a lever is - on the first face its placer looks at - and stays whatever holds it
    # (GrindstoneBlock.canSurvive: true, so FaceAttachedHorizontalDirectionalBlock.updateShape never breaks it).
    "StonecutterBlock": ("kStonecutter", "kPlaceHorizontal", {
        "getMenuProvider", "getShape", "isPathfindable", "mirror", "rotate", "useShapeForLightOcclusion", "useWithoutItem",
        "createBlockStateDefinition", "getStateForPlacement"}),
    "LoomBlock": ("kLoom", "kPlaceHorizontal", {
        "getMenuProvider", "mirror", "rotate", "useWithoutItem", "createBlockStateDefinition", "getStateForPlacement"}),
    "GrindstoneBlock": ("kGrindstone", "kPlaceRedstone", {
        "canSurvive", "getCollisionShape", "getMenuProvider", "getShape", "isPathfindable", "mirror", "rotate", "updateShape",
        "useWithoutItem", "createBlockStateDefinition", "getStateForPlacement"}),
    "SmithingTableBlock": ("kSmithingTable", "kPlaceDefault", {"getMenuProvider", "useWithoutItem"}),
    "CartographyTableBlock": ("kCartographyTable", "kPlaceDefault", {"getMenuProvider", "useWithoutItem"}),
    # Eaten a slice at a click (server/blocks/block_entities.cpp: CakeBlock.eat), on what is solid. A candle on a whole
    # one makes the cake of that candle (CandleCakeBlock: server/blocks/candles.cpp).
    "CakeBlock": ("kCake", "kPlaceDefault", {
        "canSurvive", "getAnalogOutputSignal", "getShape", "hasAnalogOutputSignal", "isPathfindable", "updateShape",
        "useItemOn", "useWithoutItem", "createBlockStateDefinition"}),
    "TntBlock": ("kTnt", "kPlaceDefault", {
        "neighborChanged", "onPlace", "onProjectileHit", "useItemOn", "createBlockStateDefinition", "dropFromExplosion",
        "playerWillDestroy", "wasExploded"}),
    # A constant redstone signal on every side (redstone_block). Placeable by the general rule;
    # the kind is what TNT's "has a neighbour signal" looks for.
    "PoweredBlock": ("kPowered", None, {"isSignalSource", "ownSignal"}),
    # `snowy` follows what lies on it (podzol); grass and mycelium also spread and die (randomTick).
    "SnowyBlock": ("kSnowy", "kPlaceSnowy", {"updateShape", "createBlockStateDefinition", "getStateForPlacement"}),
    "GrassBlock": ("kSpreading", "kPlaceSnowy", {"randomTick", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}),
    "MyceliumBlock": ("kSpreading", "kPlaceSnowy", {
        "randomTick", "updateShape", "createBlockStateDefinition", "getStateForPlacement", "animateTick"}),
    "NyliumBlock": ("kNylium", "kPlaceDefault", {"randomTick"}),
    "WeatheringCopperFullBlock": ("kPlain", "kPlaceDefault", {"isRandomlyTicking", "randomTick"}),
    "BuddingAmethystBlock": ("kBuddingAmethyst", "kPlaceDefault", {"onProjectileHit", "randomTick"}),
    "AmethystClusterBlock": ("kAmethystCluster", "kPlaceCluster", {
        "canSurvive", "getFluidState", "getShape", "mirror", "onProjectileHit", "rotate", "updateShape",
        "createBlockStateDefinition", "getStateForPlacement"}),
    # The crystal of the ice caves: the same block (AbstractCrystalClusterBlock) without the chime.
    "IceCrystalBlock": ("kIceCrystal", "kPlaceCluster", {
        "canSurvive", "getFluidState", "getShape", "mirror", "rotate", "updateShape", "animateTick", "createBlockStateDefinition",
        "getStateForPlacement"}),
    "TorchBlock": ("kTorch", "kPlaceTorch", {"canSurvive", "getShape", "updateShape", "animateTick"}, "StandingAndWallBlockItem"),
    "WallTorchBlock": ("kWallTorch", "kPlaceTorch", {
        "canSurvive", "getShape", "mirror", "rotate", "updateShape", "animateTick", "createBlockStateDefinition",
        "getStateForPlacement"}, "StandingAndWallBlockItem"),
    "RedstoneLampBlock": ("kLamp", "kPlaceLamp", {"neighborChanged", "tick", "createBlockStateDefinition", "getStateForPlacement"}),
    "SandBlock": ("kFalling", "kPlaceDefault", {"onPlace", "tick", "updateShape", "animateTick"}),
    "ColoredFallingBlock": ("kFalling", "kPlaceDefault", {"onPlace", "tick", "updateShape", "animateTick"}),
    "ConcretePowderBlock": ("kConcretePowder", "kPlaceConcretePowder", {
        "onPlace", "tick", "updateShape", "animateTick", "getStateForPlacement"}),
    # The anvil: a FallingBlock that hurts what it comes down on (falling: setHurtsEntities) and may chip of it, is
    # heard to land or to break, and opens an AnvilMenu (server/blocks/anvil.cpp), which may chip it too. Turned a quarter
    # from the way its placer looks.
    "AnvilBlock": ("kAnvil", "kPlaceRedstone", {
        "getMenuProvider", "getShape", "isPathfindable", "onPlace", "rotate", "tick", "updateShape", "useWithoutItem",
        "animateTick", "createBlockStateDefinition", "getStateForPlacement"}),
    # Suspicious sand and gravel (server/blocks/brushing.cpp): a block entity with one stack, or the table it is drawn from,
    # which a brush brings out; `dusted` is how far that is. It falls as sand does and is gone where it lands
    # (disableDrop). getMenuProvider and triggerEvent are BaseEntityBlock's (it has neither).
    "BrushableBlock": ("kBrushable", "kPlaceDefault", {
        "getMenuProvider", "onPlace", "tick", "triggerEvent", "updateShape", "animateTick", "createBlockStateDefinition"}),
    # ---- signs: a block entity that holds text (SignBlockEntity; server/blocks/signs.cpp). Standing and on a
    # wall they are one item's two blocks, as a torch's; hanging from a ceiling and from a wall too.
    "StandingSignBlock": ("kSign", "kPlaceSign", _SIGN, "StandingAndWallBlockItem"),
    "WallSignBlock": ("kWallSign", "kPlaceSign", _SIGN, "StandingAndWallBlockItem"),
    "CeilingHangingSignBlock": ("kHangingSign", "kPlaceHangingSign", _SIGN | {"getBlockSupportShape"}, "HangingSignItem"),
    "WallHangingSignBlock": ("kWallHangingSign", "kPlaceHangingSign",
                             (_SIGN - {"canSurvive"}) | {"getBlockSupportShape", "getCollisionShape", "isPathfindable"},
                             "HangingSignItem"),
    # ---- shapes: a state from how the block is placed and what stands beside it (server/blocks/block_shapes.cpp).
    # `waterlogged` is in most of them: getFluidState answers water, and updateShape asks for the
    # water's tick. A class whose updateShape does nothing else has a shape hook for its wet states
    # alone (NO_SHAPE_HOOK).
    "SlabBlock": ("kSlab", "kPlaceSlab", _SLAB),
    "StairBlock": ("kStairs", "kPlaceStairs", _STAIRS),
    "FenceBlock": ("kFence", "kPlaceCross", _CROSS | {"getOcclusionShape", "useWithoutItem"}),
    "IronBarsBlock": ("kBars", "kPlaceCross", _CROSS | {"skipRendering"}),
    "StainedGlassPaneBlock": ("kBars", "kPlaceCross", _CROSS | {"skipRendering"}),
    "WallBlock": ("kWall", "kPlaceWall", {
        "getCollisionShape", "getFluidState", "getShape", "isPathfindable", "mirror", "propagatesSkylightDown", "rotate",
        "updateShape", "createBlockStateDefinition", "getStateForPlacement"}),
    "GlazedTerracottaBlock": ("kPlain", "kPlaceHorizontal", {"mirror", "rotate", "createBlockStateDefinition", "getStateForPlacement"}),
    "ChainBlock": ("kPlain", "kPlaceChain", _CHAIN),
    "LanternBlock": ("kLantern", "kPlaceLantern", _LANTERN),
    "EndRodBlock": ("kPlain", "kPlaceEndRod", {
        "getShape", "isPathfindable", "mirror", "rotate", "animateTick", "createBlockStateDefinition", "getStateForPlacement"}),
    "WaterloggedTransparentBlock": ("kPlain", "kPlaceWaterlogged", _GRATE),
    "HugeMushroomBlock": ("kMushroom", "kPlaceMushroom", {
        "mirror", "rotate", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}),
    "BarrierBlock": ("kPlain", "kPlaceWaterlogged", {
        "getFluidState", "getRenderShape", "getShadeBrightness", "propagatesSkylightDown", "updateShape",
        "createBlockStateDefinition", "getStateForPlacement"}),
    "HeavyCoreBlock": ("kPlain", "kPlaceWaterlogged", {
        "getFluidState", "getShape", "isPathfindable", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}),
    "MangroveRootsBlock": ("kPlain", "kPlaceWaterlogged", {
        "getFluidState", "skipRendering", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}),
    # ...and the copper of them that weathers: the same class with ChangeOverTimeBlock's random tick.
    "WeatheringCopperSlabBlock": ("kSlab", "kPlaceSlab", _SLAB | _WEATHERS),
    "WeatheringCopperStairBlock": ("kStairs", "kPlaceStairs", _STAIRS | _WEATHERS),
    "WeatheringCopperBarsBlock": ("kBars", "kPlaceCross", _CROSS | {"skipRendering"} | _WEATHERS),
    "WeatheringCopperChainBlock": ("kPlain", "kPlaceChain", _CHAIN | _WEATHERS),
    "WeatheringLanternBlock": ("kLantern", "kPlaceLantern", _LANTERN | _WEATHERS),
    "WeatheringCopperGrateBlock": ("kPlain", "kPlaceWaterlogged", _GRATE | _WEATHERS),
    # ---- plants: VegetationBlock - they stand on what their class says they may (PLANT_SUPPORT),
    # and break when that goes. What bone meal does to them: MEALS.
    "FlowerBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape"}),
    "TallGrassBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape"}),
    "BushBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape"}),
    "FireflyBushBlock": ("kPlant", "kPlaceDefault", _PLANT | {"animateTick"}),
    "DryVegetationBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape", "animateTick"}),
    "ShortDryGrassBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape", "animateTick"}),
    "TallDryGrassBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape", "animateTick"}),
    "AzaleaBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape"}),
    "NetherSproutsBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape"}),
    "NetherFungusBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape"}),
    "NetherRootsBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape"}),
    "CactusFlowerBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape"}),
    # SegmentableBlock: up to four of it in one block, each placed onto the ones that are there.
    "FlowerBedBlock": ("kSegmented", "kPlaceSegment", _SEGMENTS),
    "LeafLitterBlock": ("kSegmented", "kPlaceSegment", _SEGMENTS),
    # ---- fluids: the block a fluid is by itself (server/blocks/fluids.cpp; the flow is world/fluid.*). No
    # item places it - a bucket empties the fluid, /setblock sets the block (ITEMLESS_PORTED).
    # Its block tick is the bubble column's (BubbleColumnBlock below); its random tick is lava's, which sets
    # fire to what burns around it (server/blocks/fire.cpp); its collision shape is empty for whatever cannot stand
    # on a fluid.
    "LiquidBlock": ("kLiquid", None, {
        "getCollisionShape", "getDrops", "getFluidState", "getRenderShape", "getShape", "isPathfindable", "isRandomlyTicking",
        "neighborChanged", "onPlace", "randomTick", "tick", "updateShape", "propagatesSkylightDown", "skipRendering",
        "createBlockStateDefinition"}),
    # A column of bubbles: the water over soul sand or magma, as long as it is sources all the way (LiquidBlock
    # asks for the tick that makes it, the column for the one that keeps it true: server/blocks/fluids.cpp). It is a
    # source of water to everything else; a bucket takes it whole. What it does to what is in it is physics'
    # (gen_physics.HURTS_INSIDE). No item; animateTick is the client's.
    "BubbleColumnBlock": ("kBubbleColumn", None, {
        "canSurvive", "entityInside", "getFluidState", "getRenderShape", "getShape", "tick", "updateShape", "animateTick",
        "createBlockStateDefinition"}),
    # Frosted ice (what the frost walker leaves; no item): four ages, older every second or two where it is light
    # and few of its kind are around, and water at the end - or at once, when the ice beside it went and too
    # little is left (server/blocks/ice.cpp). IceBlock.randomTick is not its own: it does not tick at random.
    # Ice itself melts by a random tick, beside a light (the same file); what a player's breaking makes of it: gen_mining.
    "IceBlock": ("kIce", "kPlaceDefault", {"animateTick", "playerDestroy", "randomTick", "skipRendering"}),
    "FrostedIceBlock": ("kFrostedIce", None, {
        "animateTick", "getCloneItemStack", "neighborChanged", "onPlace", "randomTick", "skipRendering", "tick", "createBlockStateDefinition",
        "playerDestroy"}),
    # Brittle ice: whoever lives and stands on it makes it an age older, one in twenty-four ticks (stepOn: kStepTold), and at the
    # last it breaks, and what is beside it is an age older (server/blocks/ice.cpp). Nor does it tick at random.
    "BrittleIceBlock": ("kBrittleIce", "kPlaceDefault", {
        "animateTick", "createBlockStateDefinition", "playerDestroy", "randomTick", "skipRendering", "stepOn"}),
    # Powder snow: what is in it is held and frozen, and has not fallen (physics: gen_physics.HURTS_INSIDE); a
    # block only to who has fallen far, to a falling block and to what walks on it (world::Who). Its item is the
    # bucket of it (SolidBucketItem: PORTED_ITEMS), and an empty bucket takes it up.
    "PowderSnowBlock": ("kPowderSnow", "kPlaceDefault", {
        "entityInside", "getCollisionShape", "getEntityInsideCollisionShape", "getVisualShape", "isPathfindable", "skipRendering",
        "fallOn"}, "SolidBucketItem"),
    # The conduit: wet where it is placed in water that fills its place; its updateShape asks for the tick of
    # that water and no more (NO_SHAPE_HOOK). What it does is its block entity's (ConduitBlockEntity:
    # server/blocks/conduits.cpp). getMenuProvider and triggerEvent are BaseEntityBlock's, which ask the block entity:
    # it has no menu and takes no block event.
    "ConduitBlock": ("kConduit", "kPlaceCoral", {
        "getFluidState", "getMenuProvider", "getShape", "isPathfindable", "triggerEvent", "updateShape",
        "createBlockStateDefinition", "getStateForPlacement"}),
    # ---- the sponge: it takes up the water around it when it is placed and when a block beside it
    # changes (SpongeBlock.tryAbsorbWater: server/blocks/fluids.cpp). A wet one dries where water does not stay.
    "SpongeBlock": ("kSponge", "kPlaceDefault", {"neighborChanged", "onPlace"}),
    "WetSpongeBlock": ("kWetSponge", "kPlaceDefault", {"onPlace", "animateTick"}),
    # ---- what opens. The sounds are its BlockSetType's (a gate's its WoodType's), and so is whether
    # a hand and a burst of wind open it (BlockInfo::alt). isPathfindable is a mob's question.
    "FenceGateBlock": ("kGate", "kPlaceGate", _GATE),
    "TrapDoorBlock": ("kTrapdoor", "kPlaceTrapdoor", _TRAPDOOR),
    "WeatheringCopperTrapDoorBlock": ("kTrapdoor", "kPlaceTrapdoor", _TRAPDOOR | _WEATHERS),
    # A door is two blocks, placed by a DoubleHighBlockItem; each half is what the other is (updateShape),
    # which is how a signal, wax, an axe and the weather reach the second one. getSeed is the client's.
    "DoorBlock": ("kDoor", "kPlaceDoor", _DOOR, "DoubleHighBlockItem"),
    "WeatheringCopperDoorBlock": ("kDoor", "kPlaceDoor", _DOOR | _WEATHERS, "DoubleHighBlockItem"),
    # ---- plants of two blocks. The pitcher plant's item is a plain BlockItem: the block above is
    # not cleared before it is placed, and the upper half is set all the same (setPlacedBy).
    # TallFlowerBlock adds bone meal, SmallDripleafBlock too: an item's business, and there is none.
    "DoublePlantBlock": ("kDoublePlant", "kPlaceDoublePlant", _DOUBLE_PLANT, ("DoubleHighBlockItem", "BlockItem")),
    "TallFlowerBlock": ("kDoublePlant", "kPlaceDoublePlant", _DOUBLE_PLANT, "DoubleHighBlockItem"),
    # In water alone, and always a source of it (getFluidState); no item: seagrass grows into it (bone meal).
    "TallSeagrassBlock": ("kTallSeagrass", None, _DOUBLE_PLANT | {"getCloneItemStack", "getFluidState", "getShape"}),
    # Turned to who places it, wet where it stands in water - both halves by themselves.
    "SmallDripleafBlock": ("kSmallDripleaf", "kPlaceDripleaf",
                           _DOUBLE_PLANT | {"getFluidState", "getMaxVerticalOffset", "getShape", "mirror", "rotate"},
                           "DoubleHighBlockItem"),
    # ---- what grows on farmland, and the farmland (server/blocks/crops.cpp). A crop is its `age`: how old it gets and
    # what it is then is CROPS below. Farmland is wet near water, dries, and is dirt again under what is
    # solid, when it has dried out with nothing growing on it, and under what lands on it.
    "FarmlandBlock": ("kFarmland", "kPlaceFarmland", {
        "canSurvive", "getShape", "isPathfindable", "randomTick", "tick", "updateShape", "useShapeForLightOcclusion",
        "createBlockStateDefinition", "fallOn", "getStateForPlacement"}),
    "CropBlock": ("kCrop", "kPlaceDefault", _CROP),
    "CarrotBlock": ("kCrop", "kPlaceDefault", _CROP),
    "PotatoBlock": ("kCrop", "kPlaceDefault", _CROP),
    "BeetrootBlock": ("kCrop", "kPlaceDefault", _CROP),
    "TorchflowerCropBlock": ("kCrop", "kPlaceDefault", _CROP),
    # The pitcher crop: a DoublePlantBlock that is one block until its third age, and two from there - the upper
    # half set as it grows, never by who places the pod (its getStateForPlacement and setPlacedBy are its own).
    # Its bulb is in the way of what walks (getCollisionShape, by its age: gen_physics); entityInside is a ravager's.
    "PitcherCropBlock": ("kPitcherCrop", "kPlaceDefault", _DOUBLE_PLANT | {
        "canBeReplaced(BlockState,BlockPlaceContext)", "entityInside", "getCollisionShape", "getShape", "isRandomlyTicking",
        "randomTick"}),
    "NetherWartBlock": ("kNetherWart", "kPlaceDefault", _PLANT | {
        "getCloneItemStack", "getShape", "isRandomlyTicking", "randomTick", "createBlockStateDefinition"}),
    # A stem grows as a crop does, and when it is grown puts its fruit beside it and is the attached stem
    # that points to it - which is a grown stem again when the fruit goes. Which fruit, which attached
    # stem: fields of the block (BlockInfo::alt). The attached stem has no item.
    "StemBlock": ("kStem", "kPlaceDefault", _PLANT | {"getCloneItemStack", "getShape", "randomTick", "createBlockStateDefinition"}),
    "AttachedStemBlock": ("kAttachedStem", None, _PLANT | {
        "getCloneItemStack", "getShape", "mirror", "rotate", "createBlockStateDefinition"}),
    # Shears make a carved pumpkin of it, turned to who did it, and the seeds fall out (server/blocks/block_entities.cpp).
    "PumpkinBlock": ("kPumpkin", "kPlaceDefault", {"useItemOn"}),
    # A carved pumpkin and a jack o'lantern: turned to who places it, and - on two blocks of snow, or on
    # the T of iron - the golem those make (server/blocks/golems.cpp: CarvedPumpkinBlock.trySpawnGolem),
    # and on a block of copper the copper golem and its chest.
    "CarvedPumpkinBlock": ("kCarvedPumpkin", "kPlaceHorizontal", {
        "mirror", "onPlace", "rotate", "createBlockStateDefinition", "getStateForPlacement"}),
    # ---- what grows by itself (server/blocks/growers.cpp). Sugar cane and the cactus: a column of up to three, the top one
    # older by a random tick until it puts the next on itself; gone, a tick on, where it cannot stand.
    # CactusBlock.entityInside pricks (gen_physics.HURTS_INSIDE); isPathfindable is a mob's question.
    "SugarCaneBlock": ("kSugarCane", "kPlaceDefault", {
        "canSurvive", "getShape", "randomTick", "tick", "updateShape", "createBlockStateDefinition"}),
    "CactusBlock": ("kCactus", "kPlaceDefault", {
        "canSurvive", "entityInside", "getCollisionShape", "getShape", "isPathfindable", "randomTick", "tick", "updateShape",
        "createBlockStateDefinition"}),
    # A GrowingPlantHeadBlock and its GrowingPlantBodyBlock: the head grows a block on by a random tick and is
    # the body then; the body whose head goes is a head again; either goes, a tick on, with what it grows from
    # (GROWING below). Kelp is water wherever it is. Cave vines bear berries, which a hand picks.
    "KelpBlock": ("kGrowHead", "kPlaceGrowing", _GROW_HEAD | {"getFluidState"}),
    "KelpPlantBlock": ("kGrowBody", None, _GROW_BODY | {"getFluidState"}),
    "TwistingVinesBlock": ("kGrowHead", "kPlaceGrowing", _GROW_HEAD | {"getFellFromLocation"}),
    "TwistingVinesPlantBlock": ("kGrowBody", None, _GROW_BODY | {"getFellFromLocation"}),
    "WeepingVinesBlock": ("kGrowHead", "kPlaceGrowing", _GROW_HEAD | {"getFellFromLocation"}),
    "WeepingVinesPlantBlock": ("kGrowBody", None, _GROW_BODY | {"getFellFromLocation"}),
    "CaveVinesBlock": ("kGrowHead", "kPlaceGrowing", _GROW_HEAD | {"getCloneItemStack", "useWithoutItem"}),
    "CaveVinesPlantBlock": ("kGrowBody", None, _GROW_BODY | {"createBlockStateDefinition", "useWithoutItem"}),
    # A bush on what plants stand on: four ages, berries at the last two - picked by a hand - and it pricks who
    # moves in it (gen_physics.HURTS_INSIDE).
    "SweetBerryBushBlock": ("kBerryBush", "kPlaceDefault", _PLANT | {
        "createBlockStateDefinition", "entityInside", "getCloneItemStack", "getShape", "isRandomlyTicking", "randomTick",
        "useItemOn", "useWithoutItem"}),
    # On the side of a jungle log, three ages.
    "CocoaBlock": ("kCocoa", "kPlaceCocoa", {
        "canSurvive", "createBlockStateDefinition", "getShape", "getStateForPlacement", "isPathfindable", "isRandomlyTicking",
        "mirror", "randomTick", "rotate", "updateShape"}),
    # A face on every side that holds one, and under a vine that has that face; it spreads sideways, up and down.
    "VineBlock": ("kVine", "kPlaceVine", {
        "canBeReplaced(BlockState,BlockPlaceContext)", "canSurvive", "createBlockStateDefinition", "getFellFromLocation", "getShape",
        "getStateForPlacement", "mirror", "propagatesSkylightDown", "randomTick", "rotate", "updateShape"}),
    # Bamboo: the shoot (no item: the bamboo's places it) is a stalk once one stands on it; the stalk grows to
    # sixteen at most, its leaves by how high it is. Its shapes are moved by where it stands (world::shape_offset).
    "BambooSaplingBlock": ("kBambooSapling", None, {"canSurvive", "getCloneItemStack", "getShape", "randomTick", "updateShape"}),
    "BambooStalkBlock": ("kBamboo", "kPlaceBamboo", {
        "canSurvive", "createBlockStateDefinition", "getCollisionShape", "getShape", "getStateForPlacement",
        "isCollisionShapeFullBlock", "isPathfindable", "isRandomlyTicking", "propagatesSkylightDown", "randomTick", "tick",
        "updateShape"}),
    # A mushroom: in the dark on what is solid, or on mycelium and its like in any light; it spreads while few
    # are near. Bone meal makes the huge one: its feature (MEALS).
    "MushroomBlock": ("kSmallMushroom", "kPlaceDefault", _PLANT | {"getShape", "randomTick"}),
    # The chorus: the flower grows up and branches, leaving its plant behind, until it is dead; the plant is
    # arms to what it joins. onProjectileHit: what flies and breaks blocks breaks it (Game::shot_hits_block).
    "ChorusFlowerBlock": ("kChorusFlower", "kPlaceDefault", {
        "canSurvive", "createBlockStateDefinition", "getBlockSupportShape", "isRandomlyTicking", "onProjectileHit", "randomTick",
        "tick", "updateShape"}),
    "ChorusPlantBlock": ("kChorusPlant", "kPlaceChorusPlant", {
        "canSurvive", "createBlockStateDefinition", "getShape", "getStateForPlacement", "isPathfindable",
        "propagatesSkylightDown", "tick", "updateShape"}),
    # ---- trees in the live world (server/blocks/trees.cpp). A sapling: a stage older by a random tick or bone meal, and
    # at its second the tree its TreeGrower names (a field of the block: gen_features makes the tables), four
    # of a kind in a square the big one. The mangrove's hangs under leaves first, five ages, and stands in water.
    "SaplingBlock": ("kSapling", "kPlaceDefault", _PLANT | {"getShape", "randomTick", "createBlockStateDefinition"}),
    "MangrovePropaguleBlock": ("kPropagule", "kPlacePropagule", _PLANT | {
        "getFluidState", "getShape", "randomTick", "createBlockStateDefinition", "getStateForPlacement"}),
    # Leaves: how far the nearest log is, found a tick after a block beside them changed; seven away and not
    # placed by hand, they go by a random tick. A mangrove's take bone meal: a propagule under them.
    "LeavesBlock": ("kLeaves", "kPlaceLeaves", _LEAVES),
    "TintedParticleLeavesBlock": ("kLeaves", "kPlaceLeaves", _LEAVES),
    "UntintedParticleLeavesBlock": ("kLeaves", "kPlaceLeaves", _LEAVES),
    "MangroveLeavesBlock": ("kLeaves", "kPlaceLeaves", _LEAVES),
    # Roots that hang under a block whose lower face is whole (what bone meal puts under rooted dirt).
    "HangingRootsBlock": ("kHangingRoots", "kPlaceWaterlogged", {
        "canSurvive", "getFluidState", "getShape", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}),
    # A flower pot, and the forty it is with a plant in it: a click with the plant's item pots it, an empty-handed
    # click on a potted one gives it back (server/blocks/pots.cpp). Its updateShape asks canSurvive, which is Block's:
    # yes. An eyeblossom in a pot opens and shuts with the time of day (its random tick).
    "FlowerPotBlock": ("kFlowerPot", "kPlaceDefault", {
        "getCloneItemStack", "getShape", "isPathfindable", "isRandomlyTicking", "randomTick", "updateShape", "useItemOn",
        "useWithoutItem"}),
    # ---- of the sea (server/blocks/water_plants.cpp). A coral lives while water touches it - in it, or on one of its six
    # sides - and is its dead block (a field: BlockInfo::alt[2]) a few seconds after the last of it went. The
    # plant and the fan stand on a whole face, the wall fan hangs on one; a fan's item places either.
    "CoralBlock": ("kCoralBlock", "kPlaceCoralBlock", {"tick", "updateShape", "getStateForPlacement"}),
    "BaseCoralPlantBlock": ("kCoral", "kPlaceCoral", _CORAL),
    "CoralPlantBlock": ("kCoral", "kPlaceCoral", _CORAL | _CORAL_ALIVE),
    "BaseCoralFanBlock": ("kCoral", "kPlaceCoralFan", _CORAL, "StandingAndWallBlockItem"),
    "CoralFanBlock": ("kCoral", "kPlaceCoralFan", _CORAL | _CORAL_ALIVE, "StandingAndWallBlockItem"),
    "BaseCoralWallFanBlock": ("kCoralWallFan", "kPlaceCoralFan", _CORAL_WALL, "StandingAndWallBlockItem"),
    "CoralWallFanBlock": ("kCoralWallFan", "kPlaceCoralFan", _CORAL_WALL | _CORAL_ALIVE, "StandingAndWallBlockItem"),
    # Seagrass: water wherever it is, planted only in water that fills its place; bone meal makes it the tall one.
    "SeagrassBlock": ("kSeagrass", "kPlaceSeagrass", _PLANT | {"getFluidState", "getShape", "getStateForPlacement"}),
    # Sea pickles: up to four in a block, each placed onto the ones that are there; wet where they stand in a
    # source of water (and only then alight: a state's light, which the tables have).
    "SeaPickleBlock": ("kSeaPickle", "kPlaceSeaPickle", {
        "canBeReplaced(BlockState,BlockPlaceContext)", "canSurvive", "getFluidState", "getShape", "isPathfindable",
        "propagatesSkylightDown", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}),
    # ---- what lies on a block, hangs from one or clings to one (server/blocks/attached.cpp). A carpet lies on anything
    # but air.
    "WoolCarpetBlock": ("kCarpet", "kPlaceDefault", {"canSurvive", "getShape", "updateShape"}),
    "CarpetBlock": ("kCarpet", "kPlaceDefault", {"canSurvive", "getShape", "updateShape"}),
    # The pale moss carpet: its base lies on anything but air, and it climbs the whole faces beside it - low, and
    # tall where a second one of it, without a base, hangs above (setPlacedBy puts that there, by chance).
    "MossyCarpetBlock": ("kMossyCarpet", "kPlaceMossyCarpet", {
        "canSurvive", "createBlockStateDefinition", "getCollisionShape", "getShape", "getStateForPlacement", "mirror",
        "propagatesSkylightDown", "rotate", "setPlacedBy", "updateShape"}),
    # On the whole face behind it, the first its placer looks at that holds it.
    "LadderBlock": ("kLadder", "kPlaceLadder", {
        "canSurvive", "createBlockStateDefinition", "getFellFromLocation", "getFluidState", "getShape", "getStateForPlacement", "mirror", "rotate",
        "updateShape"}),
    # On water (or ice, or more of what #supports_lily_pad has) with nothing wet above: its item places it on the
    # water its holder looks at (PlaceOnFluidBlockItem). entityInside: a boat breaks it (Game::entity_inside).
    "LilyPadBlock": ("kLilyPad", "kPlaceDefault", _PLANT | {"entityInside", "getShape"}, "PlaceOnFluidBlockItem"),
    # Layers of snow: one more onto the ones that are there; on a whole face, or on eight of itself; gone where a
    # light is near (randomTick). getCollisionShape is a state's: a layer lower than it looks.
    "SnowLayerBlock": ("kSnowLayer", "kPlaceSnowLayer", {
        "canBeReplaced(BlockState,BlockPlaceContext)", "canSurvive", "createBlockStateDefinition", "getBlockSupportShape",
        "getCollisionShape", "getShadeBrightness", "getShape", "getStateForPlacement", "getVisualShape", "isPathfindable",
        "randomTick", "updateShape", "useShapeForLightOcclusion"}),
    # A MultifaceBlock: a face on every side that holds one, one more onto the block of it that is there. The
    # lichen spreads by bone meal (MultifaceSpreader); the sculk vein by the charge of a catalyst (server/blocks/sculk.cpp).
    "MultifaceBlock": ("kMultiface", "kPlaceMultiface", {
        "canBeReplaced(BlockState,BlockPlaceContext)", "canSurvive", "createBlockStateDefinition", "getFluidState", "getShape",
        "getStateForPlacement", "mirror", "rotate", "updateShape"}),
    "GlowLichenBlock": ("kMultiface", "kPlaceMultiface", {
        "canBeReplaced(BlockState,BlockPlaceContext)", "canSurvive", "createBlockStateDefinition", "getFluidState", "getShape",
        "getStateForPlacement", "mirror", "propagatesSkylightDown", "rotate", "updateShape"}),
    "SculkVeinBlock": ("kMultiface", "kPlaceMultiface", {
        "canBeReplaced(BlockState,BlockPlaceContext)", "canSurvive", "createBlockStateDefinition", "getFluidState", "getShape",
        "getStateForPlacement", "mirror", "rotate", "updateShape"}),
    # Moss that hangs under what holds a face, or under more of itself: the lowest is the tip; gone, a tick on,
    # with what it hung from.
    "HangingMossBlock": ("kHangingMoss", "kPlaceDefault", {
        "animateTick", "canSurvive", "createBlockStateDefinition", "getShape", "propagatesSkylightDown", "tick", "updateShape"}),
    # The dirt path: dirt again, a tick on, under what is solid (as farmland is: its base block).
    "PathBlock": ("kPath", "kPlaceFarmland", {
        "canSurvive", "getShape", "getStateForPlacement", "isPathfindable", "tick", "updateShape", "useShapeForLightOcclusion"}),
    # Under a block whose middle holds something, and not in water.
    "SporeBlossomBlock": ("kSporeBlossom", "kPlaceDefault", {"animateTick", "canSurvive", "getShape", "updateShape"}),
    # Scaffolding: how far it is from what holds it up (`distance`), found a tick after anything changed; at
    # seven it falls, or breaks. Its item puts the next piece at the end of the row it is used on
    # (ScaffoldingBlockItem). Its collision shape is as who asks has it (world::Who).
    "ScaffoldingBlock": ("kScaffolding", "kPlaceScaffolding", {
        "canBeReplaced(BlockState,BlockPlaceContext)", "canSurvive", "createBlockStateDefinition", "getCollisionShape",
        "getFellFromLocation", "getFluidState", "getInteractionShape", "getShape", "getStateForPlacement", "onPlace", "tick", "updateShape"},
        "ScaffoldingBlockItem"),
    # ---- what answers a click, a hit or a step with a change of itself (server/blocks/clicked.cpp).
    # The dragon's egg: a FallingBlock (five ticks after it is placed) that is somewhere else when it is touched.
    "DragonEggBlock": ("kDragonEgg", "kPlaceDefault", {
        "animateTick", "attack", "getShape", "isPathfindable", "onPlace", "tick", "updateShape", "useWithoutItem"}),
    # The composter: what is compostable fills it by its chance, a second later it is ready, and a click takes
    # the bone meal. (Its container - a hopper's - waits for hoppers.)
    "ComposterBlock": ("kComposter", "kPlaceDefault", {
        "createBlockStateDefinition", "getAnalogOutputSignal", "getCollisionShape", "getInteractionShape", "getShape",
        "hasAnalogOutputSignal", "isPathfindable", "onPlace", "tick", "useItemOn", "useWithoutItem"}),
    # ---- cauldrons (server/blocks/cauldrons.cpp): what is used on one fills it, empties it or is washed in it
    # (CauldronInteractions, a table by what it holds); rain and snow fill one under the sky, a stalactite one
    # under its tip (tick: PointedDripstoneBlock asks for it); what burns in one is put out, and lava burns
    # (gen_physics: kInsideCauldron, kInsideLavaCauldron); a comparator reads how full it is. The four have one
    # item (Items.CAULDRON is registered for all of them), which places the empty one: the others are what it
    # becomes, and what a command sets.
    "CauldronBlock": ("kCauldron", "kPlaceDefault", {
        "getInteractionShape", "getShape", "hasAnalogOutputSignal", "isPathfindable", "tick", "useItemOn", "handlePrecipitation"}),
    "LayeredCauldronBlock": ("kCauldron", "kPlaceDefault", {
        "entityInside", "getAnalogOutputSignal", "getEntityInsideCollisionShape", "getInteractionShape", "getShape",
        "hasAnalogOutputSignal", "isPathfindable", "tick", "useItemOn", "createBlockStateDefinition", "handlePrecipitation"}),
    "LavaCauldronBlock": ("kCauldron", "kPlaceDefault", {
        "entityInside", "getAnalogOutputSignal", "getEntityInsideCollisionShape", "getInteractionShape", "getShape",
        "hasAnalogOutputSignal", "isPathfindable", "tick", "useItemOn"}),
    # The frame of the end's portal: turned to who places it, without an eye. (The eye is its item's to put in:
    # EnderEyeItem.useOn, server/blocks/portal_blocks.cpp.)
    "EndPortalFrameBlock": ("kEndPortalFrame", "kPlaceEndPortalFrame", {
        "createBlockStateDefinition", "getAnalogOutputSignal", "getShape", "getStateForPlacement", "hasAnalogOutputSignal",
        "isPathfindable", "mirror", "rotate", "useShapeForLightOcclusion"}),
    # The respawn anchor: glowstone charges it; a click on a charged one sets its player's spawn where the
    # dimension has anchors work - and blows it up where not (the overworld).
    "RespawnAnchorBlock": ("kRespawnAnchor", "kPlaceDefault", {
        "animateTick", "createBlockStateDefinition", "getAnalogOutputSignal", "hasAnalogOutputSignal", "isPathfindable",
        "useItemOn", "useWithoutItem"}),
    # Redstone ore: lit by a click, a hit or a step, dark again by a random tick. spawnAfterBreak: experience
    # (gen_mining.MINING_HOOKS).
    "RedStoneOreBlock": ("kRedstoneOre", "kPlaceDefault", {
        "animateTick", "attack", "createBlockStateDefinition", "isRandomlyTicking", "randomTick", "spawnAfterBreak", "stepOn",
        "useItemOn"}),
    # The light block: its level is its item's (the stack's block_state), an operator's click makes it one more;
    # wet in water.
    "LightBlock": ("kLight", "kPlaceWet", {
        "createBlockStateDefinition", "getCloneItemStack", "getFluidState", "getRenderShape", "getShadeBrightness", "getShape",
        "propagatesSkylightDown", "updateShape", "useWithoutItem"}),
    # ---- candles (server/blocks/candles.cpp): up to four in a block, each placed onto the ones that are there; lit by
    # flint and steel or a fire charge, put out by an empty hand, by water and by a burst of wind. On a whole
    # cake one is a cake with a candle (no item of its own: ITEMLESS_PORTED), which is eaten as a cake is.
    "CandleBlock": ("kCandle", "kPlaceCandle", {
        "animateTick", "canBeReplaced(BlockState,BlockPlaceContext)", "canSurvive", "createBlockStateDefinition",
        "getFluidState", "getShape", "getStateForPlacement", "onExplosionHit", "onProjectileHit", "updateShape", "useItemOn"}),
    "CandleCakeBlock": ("kCandleCake", None, {
        "animateTick", "canSurvive", "createBlockStateDefinition", "getAnalogOutputSignal", "getCloneItemStack", "getShape",
        "hasAnalogOutputSignal", "isPathfindable", "onExplosionHit", "onProjectileHit", "updateShape", "useItemOn",
        "useWithoutItem"}),
    # ---- beds. What one is for - who may sleep in it and when, whether it is where its sleeper comes
    # back to, whether it is gone when its sleeper rises - is the BedRule its class names
    # (BED_RULES; BlockInfo::alt), and so is how high one lies in it and how it is seen to break
    # (StrawBedBlock.spawnDestroyParticles).
    "BedBlock": ("kBed", "kPlaceBed", _BED),
    "StrawBedBlock": ("kBed", "kPlaceBed", _BED | {"spawnDestroyParticles"}),
    # The wither rose: a flower on what #supports_wither_rose has, and what lives withers in it (entityInside).
    "WitherRoseBlock": ("kPlant", "kPlaceDefault", _PLANT | {"getShape", "animateTick", "entityInside"}),
    # The eyeblossom (server/blocks/dripleaf.cpp): a flower that is open while gameplay/eyeblossom_open says so where it
    # stands - at a random tick, heard at length; and the ones around it follow, each at a tick it is asked for,
    # heard shortly. entityInside poisons a bee (the block is told, gen_physics). animateTick is the client's.
    "EyeblossomBlock": ("kEyeblossom", "kPlaceDefault", _PLANT | {"getShape", "animateTick", "entityInside", "randomTick", "tick"}),
    # The big dripleaf and its stem (server/blocks/dripleaf.cpp): a leaf on a column of stems on what #supports_big_dripleaf
    # has, turned as what it is put on or to its placer, wet in a source of water. What stands on the leaf tilts it
    # (entityInside: the block is told, gen_physics), tick by tick until it holds nothing (getCollisionShape, by its
    # tilt: gen_physics), and it comes up again; what flies tilts it at once; a signal holds it up. A leaf with a
    # leaf put on it is a stem. A stem that lost what is under or over it breaks a tick on. Bone meal: one higher.
    "BigDripleafBlock": ("kBigDripleaf", "kPlaceRedstone", {
        "canSurvive", "entityInside", "getCollisionShape", "getFluidState", "getShape", "mirror", "neighborChanged",
        "onProjectileHit", "rotate", "tick", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}),
    "BigDripleafStemBlock": ("kBigDripleafStem", None, {
        "canSurvive", "getCloneItemStack", "getFluidState", "getShape", "mirror", "rotate", "tick", "updateShape",
        "createBlockStateDefinition"}),
    # The decorated pot (server/blocks/decorated_pots.cpp): turned as its placer looks, wet in water; a block entity that
    # holds one stack - a click puts one more of the hand's item in, and the pot wobbles; a hopper fills and empties
    # it, a comparator reads it - and the four sherds its item had (POT_DECORATIONS). Broken by what #breaks_decorated_pots
    # has, or hit by what flies, it is cracked first and drops its sherds (loot: DynamicLoot), else itself with them.
    # getSounds: a cracked one sounds otherwise as it breaks - the client's, of the state (SOUND_BY_STATE).
    # getMenuProvider and triggerEvent are BaseEntityBlock's; its updateShape only asks for the tick of its water.
    "DecoratedPotBlock": ("kDecoratedPot", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "getAnalogOutputSignal", "getCloneItemStack", "getDrops", "getFluidState",
        "getMenuProvider", "getShape", "getSounds", "hasAnalogOutputSignal", "isPathfindable", "mirror", "onProjectileHit",
        "rotate", "triggerEvent", "updateShape", "useItemOn", "useWithoutItem", "createBlockStateDefinition",
        "getStateForPlacement", "playerWillDestroy"}),
    # ---- redstone (docs/conventions/redstone.md). What a state gives of a signal is a table (SIGNALS below),
    # and what the class does when it hears of a change is server/redstone/wire.cpp, diodes.cpp, switches.cpp.
    # Dust: its sides by what stands around it, its power by what arrives (RedstoneWireBlock + DefaultRedstoneWireEvaluator).
    "RedstoneWireBlock": ("kWire", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "animateTick", "canSurvive", "createBlockStateDefinition", "getDirectSignal", "getShape",
        "getSignal", "getStateForPlacement", "isSignalSource", "mirror", "neighborChanged", "onPlace", "ownSignal", "rotate",
        "shouldRedstoneWireConnectTo", "updateIndirectNeighbourShapes", "updateShape", "useWithoutItem"}),
    # The torch: off two ticks after the block it is on is powered, burnt out when it is toggled too often.
    "RedstoneTorchBlock": ("kRedstoneTorch", "kPlaceRedstoneTorch", {
        "affectNeighborsAfterRemoval", "animateTick", "canSurvive", "createBlockStateDefinition", "getDirectSignal", "getShape",
        "getSignal", "isSignalSource", "neighborChanged", "onPlace", "ownSignal", "tick", "updateShape"},
        "StandingAndWallBlockItem"),
    "RedstoneWallTorchBlock": ("kRedstoneWallTorch", "kPlaceRedstoneTorch", {
        "affectNeighborsAfterRemoval", "animateTick", "canSurvive", "createBlockStateDefinition", "getDirectSignal", "getShape",
        "getSignal", "getStateForPlacement", "isSignalSource", "mirror", "neighborChanged", "onPlace", "ownSignal", "rotate", "tick",
        "updateShape"}, "StandingAndWallBlockItem"),
    # DiodeBlock: a signal in at the back, out at the front after its delay; locked by a diode at its side.
    "RepeaterBlock": ("kRepeater", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "animateTick", "canSurvive", "createBlockStateDefinition", "getDirectSignal", "getShape",
        "getSignal", "getStateForPlacement", "isSignalSource", "mirror", "neighborChanged", "onPlace", "ownSignal", "rotate",
        "setPlacedBy", "shouldRedstoneWireConnectTo", "tick", "updateShape", "useWithoutItem"}),
    # FaceAttachedHorizontalDirectionalBlock: on a floor, a wall or a ceiling; a lever stays as it is pulled, a button
    # comes back after its ticks. entityInside is an arrow's (gen_physics.PORTED_ENTITY_HOOKS): one in a wooden
    # button holds it in (ButtonBlock.checkPressed: server/redstone/switches.cpp).
    "LeverBlock": ("kLever", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "animateTick", "canSurvive", "createBlockStateDefinition", "getDirectSignal", "getShape",
        "getStateForPlacement", "isSignalSource", "mirror", "onExplosionHit", "ownSignal", "rotate", "updateShape",
        "useWithoutItem"}),
    "ButtonBlock": ("kButton", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "canSurvive", "createBlockStateDefinition", "entityInside", "getDirectSignal", "getShape",
        "getStateForPlacement", "isSignalSource", "mirror", "onExplosionHit", "ownSignal", "rotate", "tick", "updateShape",
        "useWithoutItem"}),
    # ComparatorBlock: what it reads at its back - a signal, or what a container holds - against its sides; its
    # output is its block entity's (server/redstone/diodes.cpp).
    "ComparatorBlock": ("kComparator", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "canSurvive", "createBlockStateDefinition", "getDirectSignal", "getShape", "getSignal",
        "getStateForPlacement", "isSignalSource", "mirror", "neighborChanged", "onPlace", "ownSignal", "rotate", "setPlacedBy",
        "tick", "triggerEvent", "updateShape", "useWithoutItem"}),
    # BasePressurePlateBlock: down while something is on it, looked at again every twenty ticks (ten for the
    # weighted ones, whose power is how many are on it); what counts is its BlockSetType's (server/redstone/detectors.cpp).
    "PressurePlateBlock": ("kPlate", "kPlaceDefault", {
        "affectNeighborsAfterRemoval", "canSurvive", "createBlockStateDefinition", "entityInside", "getDirectSignal", "getShape",
        "isPossibleToRespawnInThis", "isSignalSource", "ownSignal", "tick", "updateShape"}),
    "WeightedPressurePlateBlock": ("kWeightedPlate", "kPlaceDefault", {
        "affectNeighborsAfterRemoval", "canSurvive", "createBlockStateDefinition", "entityInside", "getDirectSignal", "getShape",
        "isPossibleToRespawnInThis", "isSignalSource", "ownSignal", "tick", "updateShape"}),
    # String between two hooks: what touches it powers both hooks (TripWireHookBlock.calculateState).
    "TripWireBlock": ("kTripwire", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "createBlockStateDefinition", "entityInside", "getEntityInsideCollisionShape", "getShape",
        "getStateForPlacement", "mirror", "onPlace", "playerWillDestroy", "rotate", "tick", "updateShape"}),
    "TripWireHookBlock": ("kTripwireHook", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "canSurvive", "createBlockStateDefinition", "getDirectSignal", "getShape",
        "getStateForPlacement", "isSignalSource", "mirror", "ownSignal", "rotate", "setPlacedBy", "tick", "updateShape"}),
    # DaylightDetectorBlock: its power is the sky's light where it stands, by the hour - looked at every twentieth tick
    # of the game by its block entity; a click turns it over (server/redstone/detectors.cpp).
    "DaylightDetectorBlock": ("kDaylightDetector", "kPlaceDefault", {
        "createBlockStateDefinition", "getMenuProvider", "getShape", "isSignalSource", "ownSignal", "triggerEvent",
        "useShapeForLightOcclusion", "useWithoutItem"}),
    # NoteBlock: its instrument by what is over and under it, its note by a click; a signal plays it (a block event).
    "NoteBlock": ("kNoteBlock", "kPlaceRedstone", {
        "attack", "createBlockStateDefinition", "getStateForPlacement", "neighborChanged", "triggerEvent", "updateShape",
        "useItemOn", "useWithoutItem"}),
    # TargetBlock: powered by what hits it - the nearer its middle, the more (onProjectileHit: Game::shot_hits_block)
    # - for the ticks that follow.
    "TargetBlock": ("kTarget", "kPlaceDefault", {
        "createBlockStateDefinition", "isSignalSource", "onPlace", "onProjectileHit", "ownSignal", "tick"}),
    # A chest that gives a signal while it is open (TrappedChestBlockEntity.signalOpenCount): a chest in everything else.
    "TrappedChestBlock": ("kChest", "kPlaceChest", _CHEST | {"getDirectSignal", "isSignalSource", "ownSignal"}),
    # CopperBulbBlock: lit and dark by turns, at each signal that arrives.
    "CopperBulbBlock": ("kCopperBulb", "kPlaceDefault", {
        "createBlockStateDefinition", "getAnalogOutputSignal", "hasAnalogOutputSignal", "neighborChanged", "onPlace"}),
    "WeatheringCopperBulbBlock": ("kCopperBulb", "kPlaceDefault", {
        "createBlockStateDefinition", "getAnalogOutputSignal", "hasAnalogOutputSignal", "neighborChanged", "onPlace"} | _WEATHERS),
    # LightningRodBlock: powered for eight ticks by a bolt that strikes it (server/lightning.cpp: onLightningStrike).
    "LightningRodBlock": ("kLightningRod", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "animateTick", "createBlockStateDefinition", "getDirectSignal", "getFluidState", "getShape",
        "getStateForPlacement", "isPathfindable", "isSignalSource", "mirror", "onPlace", "ownSignal", "rotate", "tick",
        "updateShape"}),
    "WeatheringLightningRodBlock": ("kLightningRod", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "animateTick", "createBlockStateDefinition", "getDirectSignal", "getFluidState", "getShape",
        "getStateForPlacement", "isPathfindable", "isSignalSource", "mirror", "onPlace", "ownSignal", "rotate", "tick",
        "updateShape"} | _WEATHERS),
    # Pistons (server/redstone/pistons.cpp): the base asks for a block event when its signal comes or goes; the event moves
    # the blocks before it - each a moving_piston with a block entity for the two ticks it takes - and the head is
    # the arm of one that is out. Neither the head nor a block on its way has an item.
    "PistonBaseBlock": ("kPiston", "kPlaceRedstone", {
        "createBlockStateDefinition", "getShape", "getStateForPlacement", "isPathfindable", "mirror", "neighborChanged", "onPlace",
        "rotate", "setPlacedBy", "triggerEvent", "useShapeForLightOcclusion"}),
    "PistonHeadBlock": ("kPistonHead", None, {
        "affectNeighborsAfterRemoval", "canSurvive", "createBlockStateDefinition", "getCloneItemStack", "getShape", "isPathfindable",
        "mirror", "neighborChanged", "playerWillDestroy", "rotate", "updateShape", "useShapeForLightOcclusion"}),
    "MovingPistonBlock": ("kMovingPiston", None, {
        "createBlockStateDefinition", "destroy", "getCloneItemStack", "getCollisionShape", "getDrops", "getMenuProvider",
        "getRenderShape", "getShape", "isPathfindable", "mirror", "rotate", "triggerEvent", "useWithoutItem"}),
    # The containers of redstone: their stacks are a Chest's (Game::chests_), behind a menu of their own size.
    # HopperBlock: it takes from what is over it and gives to what it points at, a stack every eighth tick, unless a
    # signal holds it (server/redstone/hoppers.cpp). DispenserBlock, DropperBlock: a signal that arrives sends one stack out -
    # dropped, used, or put into the container before it (server/redstone/dispensers.cpp).
    "HopperBlock": ("kHopper", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "createBlockStateDefinition", "entityInside", "getAnalogOutputSignal",
        "getInteractionShape", "getMenuProvider", "getShape", "getStateForPlacement", "hasAnalogOutputSignal", "isPathfindable",
        "mirror", "neighborChanged", "onPlace", "rotate", "triggerEvent", "useWithoutItem"}),
    "DropperBlock": ("kDropper", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "createBlockStateDefinition", "getAnalogOutputSignal", "getMenuProvider",
        "getStateForPlacement", "hasAnalogOutputSignal", "mirror", "neighborChanged", "rotate", "tick", "triggerEvent",
        "useWithoutItem"}),
    "DispenserBlock": ("kDispenser", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "createBlockStateDefinition", "getAnalogOutputSignal", "getMenuProvider",
        "getStateForPlacement", "hasAnalogOutputSignal", "mirror", "neighborChanged", "rotate", "tick", "triggerEvent",
        "useWithoutItem"}),
    # CrafterBlock: a signal that arrives makes what its nine stacks make, four ticks on, and sends it out as a
    # dropper does (server/redstone/dispensers.cpp); a slot of it can be shut (CrafterBlockEntity).
    "CrafterBlock": ("kCrafter", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "createBlockStateDefinition", "getAnalogOutputSignal", "getMenuProvider",
        "getStateForPlacement", "hasAnalogOutputSignal", "mirror", "neighborChanged", "rotate", "setPlacedBy", "tick",
        "triggerEvent", "useWithoutItem"}),
    # Rails (server/redstone/rails.cpp): a rail takes the shape that joins it to the rails around it (RailState); a powered one
    # is on while a signal reaches it along at most eight of its kind; a detector is pressed by a minecart, and a comparator
    # reads what that carries.
    "RailBlock": ("kRail", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "canSurvive", "createBlockStateDefinition", "getFluidState", "getShape",
        "getStateForPlacement", "mirror", "neighborChanged", "onPlace", "rotate", "updateShape"}),
    "PoweredRailBlock": ("kPoweredRail", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "canSurvive", "createBlockStateDefinition", "getFluidState", "getShape",
        "getStateForPlacement", "mirror", "neighborChanged", "onPlace", "rotate", "updateShape"}),
    "DetectorRailBlock": ("kDetectorRail", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "canSurvive", "createBlockStateDefinition", "entityInside", "getAnalogOutputSignal",
        "getDirectSignal", "getFluidState", "getShape", "getStateForPlacement", "hasAnalogOutputSignal", "isSignalSource",
        "mirror", "neighborChanged", "onPlace", "ownSignal", "rotate", "tick", "updateShape"}),
    # ---- heads and banners (server/blocks/heads.cpp): a block entity that is what its item was - whose head it is, what
    # it sounds like on a note block, its name; a banner's patterns and name. A head is `powered` under a signal
    # (a client moves a dragon's jaw by it) and stands anywhere; a banner stands on, or hangs against, what is
    # solid. getMenuProvider and triggerEvent are BaseEntityBlock's, which ask the block entity: it has neither.
    # PlayerHeadItem.getName is the item's (item/codec.cpp). WitherSkullBlock.setPlacedBy: the third skull on a T
    # of soul sand is a wither (checkSpawn).
    "SkullBlock": ("kSkull", "kPlaceHead", _SKULL, _HEAD_ITEMS),
    "WallSkullBlock": ("kWallSkull", "kPlaceHead", _WALL_SKULL, _HEAD_ITEMS),
    "PiglinWallSkullBlock": ("kWallSkull", "kPlaceHead", _WALL_SKULL, _HEAD_ITEMS),
    "PlayerHeadBlock": ("kSkull", "kPlaceHead", _SKULL, _HEAD_ITEMS),
    "PlayerWallHeadBlock": ("kWallSkull", "kPlaceHead", _WALL_SKULL, _HEAD_ITEMS),
    "WitherSkullBlock": ("kSkull", "kPlaceHead", _SKULL | {"setPlacedBy"}, _HEAD_ITEMS),
    "WitherWallSkullBlock": ("kWallSkull", "kPlaceHead", _WALL_SKULL | {"setPlacedBy"}, _HEAD_ITEMS),
    "BannerBlock": ("kBanner", "kPlaceBanner", _BANNER, "BannerItem"),
    "WallBannerBlock": ("kWallBanner", "kPlaceBanner", _BANNER, "BannerItem"),
    # The shelf mushroom: on the whole face behind it; bone meal makes it the larger of its two. What comes down
    # on it bounces (its setting, which the physics reads) and is heard to (bounceOn: gen_physics).
    "ShelfMushroomBlock": ("kShelfMushroom", "kPlaceShelfMushroom", {
        "bounceOn", "canSurvive", "createBlockStateDefinition", "getShape", "getStateForPlacement", "isPathfindable", "mirror",
        "rotate", "updateShape"}),
    # ---- eggs (server/blocks/eggs.cpp). A turtle's: up to four in a block, cracking on sand by random ticks - at night
    # nearly always, by day one time in five hundred - until each is a small turtle; broken by what steps or falls
    # on them, and one at a time by who mines them. A sniffer's cracks twice by its own ticks and is a small sniffer
    # at the third, in half the time on moss. Frogspawn lies on still water with nothing wet over it and is two to
    # five tadpoles when its tick comes. (entityInside: a falling block breaks it - gen_physics.)
    "TurtleEggBlock": ("kTurtleEgg", "kPlaceTurtleEgg", {
        "canBeReplaced(BlockState,BlockPlaceContext)", "createBlockStateDefinition", "fallOn", "getShape",
        "getStateForPlacement", "onPlace", "playerDestroy", "randomTick", "stepOn"}),
    "SnifferEggBlock": ("kSnifferEgg", "kPlaceDefault", {
        "createBlockStateDefinition", "getShape", "isPathfindable", "onPlace", "tick"}),
    "FrogspawnBlock": ("kFrogspawn", "kPlaceDefault", {
        "canSurvive", "entityInside", "getShape", "onPlace", "tick", "updateShape"}, "PlaceOnFluidBlockItem"),
    # A pulse of two ticks out of its back when the block before its face changes shape.
    "ObserverBlock": ("kObserver", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "createBlockStateDefinition", "getDirectSignal", "getSignal", "getStateForPlacement",
        "isSignalSource", "mirror", "onPlace", "ownSignal", "rotate", "shouldRedstoneWireConnectTo", "tick", "updateShape"}),
    # ShelfBlock (server/blocks/shelves.cpp): three stacks that are seen, swapped with the hand that clicks one - and, under
    # a signal, with the hotbar, three shelves in a row at most (SideChainPartBlock). Its stacks are a Chest's: a
    # hopper fills and empties it. getMenuProvider and triggerEvent are BaseEntityBlock's (it has neither); its
    # updateShape only asks for the tick of its water (NO_SHAPE_HOOK).
    "ShelfBlock": ("kShelf", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "createBlockStateDefinition", "getAnalogOutputSignal", "getFluidState",
        "getMenuProvider", "getShape", "getStateForPlacement", "hasAnalogOutputSignal", "isPathfindable", "mirror",
        "neighborChanged", "onPlace", "rotate", "triggerEvent", "updateShape", "useItemOn", "useShapeForLightOcclusion"}),
    # ---- what holds a few stacks and shows them (server/blocks/bookshelves.cpp, ender_chests.cpp, jukeboxes.cpp,
    # campfires.cpp). Their stacks are a Chest's, like a shelf's; getMenuProvider and triggerEvent are
    # BaseEntityBlock's, which ask a block entity that has neither.
    # ChiseledBookShelfBlock: six books, each put into and taken out of the sixth of its front that is clicked -
    # its state says which are there, a comparator which was touched last. A hopper fills and empties it.
    "ChiseledBookShelfBlock": ("kChiseledBookshelf", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "createBlockStateDefinition", "getAnalogOutputSignal", "getMenuProvider",
        "getStateForPlacement", "hasAnalogOutputSignal", "mirror", "rotate", "triggerEvent", "useItemOn", "useWithoutItem"}),
    # EnderChestBlock: the 27 stacks are its opener's own (Player.enderChestInventory), the lid the block's - a
    # chest's, counted and rechecked as a chest's is (tick). Its updateShape only asks for the tick of its water.
    "EnderChestBlock": ("kEnderChest", "kPlaceRedstone", {
        "animateTick", "createBlockStateDefinition", "getFluidState", "getMenuProvider", "getShape", "getStateForPlacement",
        "isPathfindable", "mirror", "rotate", "tick", "triggerEvent", "updateShape", "useWithoutItem"}),
    # JukeboxBlock: one disc, which plays as long as its song is (JukeboxSongPlayer) and gives a signal while it
    # does; a comparator reads which song. setPlacedBy: an item that carries a disc places one that has it.
    # getStateForPlacement, neighborChanged, updateShape: `playlist_mode`, by the container over it (JukeboxBlockEntity.isInPlaylistMode).
    "JukeboxBlock": ("kJukebox", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "createBlockStateDefinition", "getAnalogOutputSignal", "getMenuProvider", "getStateForPlacement",
        "hasAnalogOutputSignal", "isSignalSource", "neighborChanged", "ownSignal", "setPlacedBy", "triggerEvent", "updateShape", "useItemOn",
        "useWithoutItem"}),
    # CampfireBlock: four things cook on it, each for itself, while it is lit; what lives burns in it
    # (gen_physics: kInsideTold); a shovel, water and a splash of it put it out, what burns lights it. Smoke
    # rises higher over hay (signal_fire). BlockInfo::alt[0]: fireDamage.
    "CampfireBlock": ("kCampfire", "kPlaceRedstone", {
        "entityInside", "getFluidState", "getMenuProvider", "getShape", "isPathfindable", "mirror", "onProjectileHit",
        "rotate", "triggerEvent", "updateShape", "useItemOn", "animateTick", "createBlockStateDefinition",
        "getStateForPlacement"}),
    # BrewingStandBlock (server/blocks/brewing.cpp): three bottles, a reagent and fuel behind a BrewingStandMenu; what the
    # reagent makes of the bottles is recipes (gen_game.Recipes: `brewing`). Its state says which bottles stand.
    "BrewingStandBlock": ("kBrewingStand", "kPlaceDefault", {
        "affectNeighborsAfterRemoval", "animateTick", "createBlockStateDefinition", "getAnalogOutputSignal", "getMenuProvider",
        "getShape", "hasAnalogOutputSignal", "isPathfindable", "triggerEvent", "useWithoutItem"}),
    # LecternBlock (server/blocks/lecterns.cpp): one book, read where it lies - a LecternMenu, whose buttons turn its page
    # and take it; a page that turns is a signal for two ticks (tick), and a comparator reads the page.
    "LecternBlock": ("kLectern", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "createBlockStateDefinition", "getAnalogOutputSignal", "getCollisionShape",
        "getDirectSignal", "getMenuProvider", "getOcclusionShape", "getShape", "getStateForPlacement", "hasAnalogOutputSignal",
        "isPathfindable", "isSignalSource", "mirror", "ownSignal", "rotate", "tick", "triggerEvent", "useItemOn",
        "useShapeForLightOcclusion", "useWithoutItem"}),
    # ShulkerBoxBlock (server/blocks/shulker_boxes.cpp): a chest's 27 stacks that stay in it when it is broken (its item
    # carries them: gen_mining.READ_COPIES), behind a lid that takes ten ticks to open - its shape is its block
    # entity's (gen_physics.MOVING_SHAPE), what is in the lid's way is pushed, and while it is not shut only the
    # face opposite the lid holds anything (Game::face_sturdy). On the clicked face.
    # ---- the copper golem's statue (server/blocks/statues.cpp): turned to who places it, wet in water, in the pose its
    # item names (BLOCK_STATE) - the next of the four at a click, which a comparator reads. Its block entity keeps
    # the name; it stays through wax, an axe and the weather (shouldChangedStateKeepBlockEntity). An axe on one
    # that has not weathered makes the golem of it again. getMenuProvider and triggerEvent are BaseEntityBlock's
    # (it has neither); its updateShape only asks for the tick of its water (NO_SHAPE_HOOK).
    "CopperGolemStatueBlock": ("kGolemStatue", "kPlaceRedstone", _STATUE),
    "WeatheringCopperGolemStatueBlock": ("kGolemStatue", "kPlaceRedstone", _STATUE | _WEATHERS),
    # ---- the dried ghast (server/blocks/statues.cpp): turned to who places it; in water it soaks, a level every 5000
    # ticks or so (a random tick asks for the tick), and at the fourth is a small happy ghast; out of water it
    # dries again. Its updateShape only asks for the tick of its water. animateTick is the client's.
    "DriedGhastBlock": ("kDriedGhast", "kPlaceRedstone", {
        "getFluidState", "getShape", "isPathfindable", "mirror", "randomTick", "rotate", "tick", "updateShape", "animateTick",
        "createBlockStateDefinition", "getStateForPlacement", "setPlacedBy"}),
    # ---- the sulfur spike (server/blocks/speleothems.cpp): SpeleothemBlock - a column that points up from what holds it
    # or down, each block as thick as its place in the column says; one that hangs falls when what holds it
    # goes, and hurts what it lands on; one that hangs under its block of sulfur grows, and grows the one under
    # it. onProjectileHit: a trident that comes fast breaks it. Its shape is moved by where it stands
    # (gen_physics.MOVED_SHAPE).
    "SulfurSpikeBlock": ("kSpeleothem", "kPlaceRedstone", {
        "canSurvive", "getFluidState", "getMaxHorizontalOffset", "getShape", "isCollisionShapeFullBlock", "isPathfindable",
        "onProjectileHit", "randomTick", "tick", "updateShape", "createBlockStateDefinition", "getStateForPlacement"}),
    # The pointed dripstone, the other one: it grows only with water over the block it hangs from, to seven
    # blocks; it drips - what is over that block fills a cauldron under its tip, and mud there is clay
    # (randomTick); what falls onto a tip that stands is hurt the more (fallOn: gen_physics, kFallStalagmite).
    # animateTick - the drops - is the client's.
    "PointedDripstoneBlock": ("kSpeleothem", "kPlaceRedstone", {
        "canSurvive", "getFluidState", "getMaxHorizontalOffset", "getShape", "isCollisionShapeFullBlock", "isPathfindable",
        "onProjectileHit", "randomTick", "tick", "updateShape", "animateTick", "createBlockStateDefinition", "fallOn",
        "getStateForPlacement"}),
    # The icicle, the third: it grows down alone, to four blocks and never to meet what stands under it, where it would not melt; where
    # it would - beside a light, over what #melts_icicle_above has, where water does not stay - it falls or breaks by a random tick, but
    # for the block it hangs or stands by. `attached`: whether a hand placed it as that block.
    "IcicleBlock": ("kSpeleothem", "kPlaceRedstone", {
        "canSurvive", "getFluidState", "getMaxHorizontalOffset", "getShape", "isCollisionShapeFullBlock", "isPathfindable",
        "onProjectileHit", "randomTick", "tick", "updateShape", "animateTick", "createBlockStateDefinition", "fallOn",
        "getStateForPlacement"}),
    "ShulkerBoxBlock": ("kShulkerBox", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "getAnalogOutputSignal", "getBlockSupportShape", "getDrops", "getMenuProvider",
        "getShape", "hasAnalogOutputSignal", "mirror", "propagatesSkylightDown", "rotate", "triggerEvent",
        "useWithoutItem", "createBlockStateDefinition", "getStateForPlacement", "playerWillDestroy"}),
    # ---- fire (server/blocks/fire.cpp). Neither has an item (ITEMLESS_PORTED): flint and steel, a fire charge, lava, an
    # explosion and a command set it - as soul fire on what is of #soul_fire_base_blocks, as fire anywhere else
    # (BaseFireBlock.getState). Fire ages at a tick it asks for itself, burns what burns around it (the two maps
    # FireBlock.bootStrap fills: gen.py's fire::kOdds), spreads, and goes out - in the rain too; soul fire only
    # stands. What either does to who is in it is physics' (gen_physics.HURTS_INSIDE). onPlace lights a portal in a
    # frame of obsidian (server/blocks/portal_blocks.cpp). animateTick is the client's.
    "FireBlock": ("kFire", None, {
        "canSurvive", "entityInside", "getShape", "onPlace", "tick", "updateShape", "animateTick",
        "createBlockStateDefinition", "getStateForPlacement"}),
    "SoulFireBlock": ("kSoulFire", None, {
        "canSurvive", "entityInside", "getShape", "onPlace", "updateShape", "animateTick", "getStateForPlacement"}),
    # ---- the sculk catalyst (server/blocks/sculk.cpp): it blooms where something dies within eight blocks of it that
    # would have left experience, and what that was worth spreads from there as sculk (SculkSpreader, in its block
    # entity: the cursors a Gadget keeps). Its tick ends the bloom. getMenuProvider and triggerEvent are
    # BaseEntityBlock's (it has neither); spawnAfterBreak: experience (gen_mining.MINING_HOOKS).
    "SculkCatalystBlock": ("kSculkCatalyst", "kPlaceDefault", {
        "getMenuProvider", "spawnAfterBreak", "tick", "triggerEvent", "createBlockStateDefinition"}),
    # ---- potent sulfur (server/blocks/geysers.cpp): under water it is wet, and over magma (#causes_periodic_geyser_eruptions)
    # a geyser that sleeps and erupts by turns, over lava a geyser that erupts without end (validBlockState: its
    # placement and its updateShape). Its block entity ticks by its state: what is in the gas over its water is
    # made sick, what is in the column of an eruption is thrown up, a countdown turns the one state into the other.
    # onPlace: an eruption that starts is heard and shown (a block event: triggerEvent). animateTick is the client's.
    # ---- the bell (server/blocks/bells.cpp): on the floor, under a ceiling, on a wall or between two (getStateForPlacement,
    # canSurvive, updateShape); it rings - a block event of its block entity, triggerEvent - for a click on its side
    # (useWithoutItem), what flies into its side (onProjectileHit), a signal that comes (neighborChanged) and a burst
    # of wind (onExplosionHit: EXPLOSION_HIT_PORTED). Its shapes are tables; it is no path (isPathfindable).
    "BellBlock": ("kBell", "kPlaceRedstone", {
        "canSurvive", "getCollisionShape", "getMenuProvider", "getShape", "isPathfindable", "mirror", "neighborChanged",
        "onExplosionHit", "onProjectileHit", "rotate", "triggerEvent", "updateShape", "useWithoutItem",
        "createBlockStateDefinition", "getStateForPlacement"}),
    # ---- the blocks of a game master (server/blocks/game_master.cpp): a block entity that holds names and numbers, a screen its
    # client opens by itself for a game master in creative mode (useWithoutItem), a packet that screen sends back.
    # JigsawBlock: its orientation is the face that was clicked and the way its placer looks (getStateForPlacement).
    "JigsawBlock": ("kJigsaw", "kPlaceRedstone", {
        "mirror", "rotate", "useWithoutItem", "createBlockStateDefinition", "getStateForPlacement"}, "GameMasterBlockItem"),
    # StructureBlock: its author is who placed it (setPlacedBy); a signal that comes sets it off (neighborChanged).
    "StructureBlock": ("kStructureBlock", "kPlaceRedstone", {
        "getMenuProvider", "neighborChanged", "triggerEvent", "useWithoutItem", "createBlockStateDefinition", "setPlacedBy"},
        "GameMasterBlockItem"),
    # TestBlock: the mode its item names (getStateForPlacement, getCloneItemStack); a signal that comes sets it off
    # (neighborChanged), one that starts gives one (ownSignal: SIGNALS) until it is reset (tick).
    "TestBlock": ("kTestBlock", "kPlaceRedstone", {
        "getCloneItemStack", "getMenuProvider", "neighborChanged", "ownSignal", "tick", "triggerEvent", "useWithoutItem",
        "createBlockStateDefinition", "getStateForPlacement"}, "GameMasterBlockItem"),
    "TestInstanceBlock": ("kTestInstance", "kPlaceRedstone", {"getMenuProvider", "triggerEvent", "useWithoutItem"},
                          "GameMasterBlockItem"),
    # ---- the beacon (server/blocks/beacons.cpp): its menu (useWithoutItem), its beam, its pyramid and what it gives - its block
    # entity's tick. getMenuProvider and triggerEvent are BaseEntityBlock's.
    "BeaconBlock": ("kBeacon", "kPlaceDefault", {"getMenuProvider", "triggerEvent", "useWithoutItem"}),
    # ---- the vault (server/blocks/vaults.cpp): its front to its placer; awake, it takes its key for a reward (useItemOn), which
    # its block entity's tick throws out. getMenuProvider and triggerEvent are BaseEntityBlock's.
    "VaultBlock": ("kVault", "kPlaceRedstone", {
        "getMenuProvider", "mirror", "rotate", "triggerEvent", "useItemOn", "createBlockStateDefinition", "getStateForPlacement"}),
    "PotentSulfurBlock": ("kPotentSulfur", "kPlaceRedstone", {
        "getMenuProvider", "onPlace", "triggerEvent", "updateShape", "animateTick", "createBlockStateDefinition",
        "getStateForPlacement"}),
    # ---- the enchanting table (server/blocks/enchanting.cpp): its menu (useWithoutItem: EnchantmentMenu), whose offers are
    # drawn from its player's seed and the bookshelves around it. Its block entity holds its name; the book that
    # turns is the client's (getTicker). getMenuProvider and triggerEvent are BaseEntityBlock's.
    # ---- the command blocks (server/blocks/command_blocks.cpp): placed by a game master alone, facing away from where it
    # looks most (getStateForPlacement, setPlacedBy); a signal that comes runs one (neighborChanged, tick), a repeating
    # one runs every tick while it is powered or automatic, and each runs the chain command blocks ahead of it; a
    # comparator reads whether its last command succeeded; a game master's click is its screen (useWithoutItem).
    "CommandBlock": ("kCommandBlock", "kPlaceRedstone", {
        "getAnalogOutputSignal", "getMenuProvider", "hasAnalogOutputSignal", "mirror", "neighborChanged", "rotate", "tick",
        "triggerEvent", "useWithoutItem", "createBlockStateDefinition", "getStateForPlacement", "setPlacedBy"},
        "GameMasterBlockItem"),
    # ---- the bee nest and the beehive (server/blocks/hives.cpp): turned to who places them; full of honey, shears give its
    # combs and a bottle its honey (useItemOn) - and the bees come out, angry, unless a campfire smokes under it; the
    # bees in it come out when it is broken (playerDestroy, getDrops of an explosion), when fire is beside it
    # (updateShape), and on their own when their time is up (its block entity's tick). A comparator reads its honey. An
    # explosion of any kind angers the bees about it (onExplosionHit: Game::anger_bees_near).
    "BeehiveBlock": ("kBeehive", "kPlaceRedstone", {
        "getAnalogOutputSignal", "getCloneItemStack", "getDrops", "getMenuProvider", "hasAnalogOutputSignal", "mirror",
        "onExplosionHit", "rotate", "triggerEvent", "updateShape", "useItemOn", "animateTick", "createBlockStateDefinition",
        "getStateForPlacement", "playerDestroy", "playerWillDestroy"}),
    "EnchantingTableBlock": ("kEnchantingTable", "kPlaceDefault", {
        "getMenuProvider", "getShape", "isPathfindable", "triggerEvent", "useShapeForLightOcclusion", "useWithoutItem",
        "animateTick"}),
    # ---- the spawner (server/blocks/spawners.cpp): its block entity makes what its tag says while a player is near
    # (BaseSpawner.serverTick), asking the spawn rules of what it makes (server/mobs/spawn_rules.cpp); block event 1 is
    # its clients' (triggerEvent: BaseEntityBlock's, to SpawnerBlockEntity); broken, it drops experience
    # (spawnAfterBreak: gen_mining.MINING_HOOKS). getMenuProvider is BaseEntityBlock's (none: it is no menu).
    "SpawnerBlock": ("kSpawner", "kPlaceDefault", {"getMenuProvider", "spawnAfterBreak", "triggerEvent"}),
    # ---- the trial spawner (server/blocks/trial_spawners.cpp): its block entity finds players who see it, makes mobs by how
    # many they are until they are beaten, throws out a reward for each and rests - the six states of its block; a player with
    # a bad omen makes it ominous. What it makes is a TrialSpawnerConfig's (gen_trials.py). getMenuProvider and triggerEvent
    # are BaseEntityBlock's (it has neither).
    "TrialSpawnerBlock": ("kTrialSpawner", "kPlaceDefault", {"getMenuProvider", "triggerEvent", "createBlockStateDefinition"}),
    # ---- the portals (server/blocks/portal_blocks.cpp). None has an item (ITEMLESS_PORTED): a fire in a frame of obsidian lights
    # a nether portal (BaseFireBlock.onPlace: PortalShape), twelve eyes in their frames make an end portal
    # (EnderEyeItem.useOn), a command sets any. entityInside of each hands what is in it to Game::set_inside_portal
    # (server/portals.cpp: what crosses); getCloneItemStack is nothing; getShape, animateTick, getRenderShape are the
    # client's.
    # NetherPortalBlock: a block no longer in a whole frame is air (updateShape). randomTick lets a zombified piglin out
    # now and then (Game::random_tick_portal).
    "NetherPortalBlock": ("kNetherPortal", None, {
        "entityInside", "getCloneItemStack", "getShape", "randomTick", "rotate", "updateShape", "animateTick",
        "createBlockStateDefinition"}),
    # EndPortalBlock: what meets its shape is in it (getEntityInsideCollisionShape: phys::check_inside_leg); no fluid
    # takes its place (canBeReplaced: fluid_facts). Its block entity has nothing of its own. getMenuProvider and
    # triggerEvent are BaseEntityBlock's (it has neither).
    "EndPortalBlock": ("kEndPortal", None, {
        "canBeReplaced(BlockState,Fluid)", "entityInside", "getCloneItemStack", "getEntityInsideCollisionShape",
        "getMenuProvider", "getRenderShape", "getShape", "triggerEvent", "animateTick"}),
    # EndGatewayBlock: its block entity's age, its cooldown and its exit (TheEndGatewayBlockEntity: portalTick, block
    # event 1 - triggerEvent); what is in it while it is not cooling down is handed on.
    "EndGatewayBlock": ("kEndGateway", None, {
        "canBeReplaced(BlockState,Fluid)", "entityInside", "getCloneItemStack", "getMenuProvider", "getRenderShape",
        "triggerEvent", "animateTick"}),
    # ---- the creaking heart (server/blocks/creaking_hearts.cpp): between two pale oak logs that lie as it does it is awake while
    # gameplay/creaking_active says so (updateShape and tick, getStateForPlacement), and its block entity makes a creaking for a
    # player near it, minds how far that is (a comparator reads it) and is hit in its stead. It is gone with the block, however
    # that goes (onExplosionHit, playerWillDestroy: gen_mining.MINING_HOOKS). getMenuProvider and triggerEvent are BaseEntityBlock's
    # (it has neither); rotate is a template's.
    "CreakingHeartBlock": ("kCreakingHeart", "kPlaceRedstone", {
        "affectNeighborsAfterRemoval", "getAnalogOutputSignal", "getMenuProvider", "hasAnalogOutputSignal", "onExplosionHit",
        "rotate", "tick", "triggerEvent", "updateShape", "animateTick", "createBlockStateDefinition", "getStateForPlacement",
        "playerWillDestroy"}),
    # ---- what hears (server/blocks/sculk_sensors.cpp, server/blocks/sculk_shriekers.cpp; docs/conventions/game-events.md): the
    # block entity of each is a listener (VibrationSystem: server/vibrations.cpp).
    # SculkSensorBlock: active for thirty ticks with the signal of how near what it heard was (SIGNALS), then deaf for ten
    # (tick); a comparator reads what kind of thing it was. What steps on one is heard whatever it is (stepOn:
    # gen_physics.PORTED_ENTITY_HOOKS). getMenuProvider and triggerEvent are BaseEntityBlock's (it has neither);
    # spawnAfterBreak: experience (gen_mining.MINING_HOOKS).
    "SculkSensorBlock": ("kSculkSensor", "kPlaceWet", _SENSOR),
    # CalibratedSculkSensorBlock: hears twice as far, and only what the signal at its back says; turned the way its placer
    # looks, and it gives nothing out of its front (getSignal: SIGNALS).
    "CalibratedSculkSensorBlock": ("kSculkSensor", "kPlaceRedstone", _SENSOR | {"getSignal", "mirror", "rotate"}),
    # SculkShriekerBlock: it shrieks for ninety ticks at a player who steps on it or whom a sensor heard, and answers when
    # that is over (tick) - or when it is broken meanwhile.
    "SculkShriekerBlock": ("kSculkShrieker", "kPlaceWet", {
        "getCollisionShape", "getFluidState", "getMenuProvider", "getOcclusionShape", "spawnAfterBreak", "tick", "triggerEvent",
        "updateShape", "useShapeForLightOcclusion", "createBlockStateDefinition", "getStateForPlacement", "stepOn"}),
}
# AbstractBedBlock.getBedEnvironmentAttribute, by class: the environment attribute whose value - a
# BedRule - the bed asks where it stands (its dimension's value: dimension::Type::bed_rules) - and
# getSleepHeight: the top of the state's own shape, or (StrawBedBlock) of the foot's whichever
# half is asked - and what its destroyOnUse and destroyOnLeave do: "blast", BedBlock's (it blows up;
# leaving does nothing), or "gone", StrawBedBlock's (destroyBed, both).
# CropBlock, by class: getMaxAge(), whether its randomTick draws one in three before it does anything
# (BeetrootBlock, TorchflowerCropBlock: "if (random.nextInt(3) != 0) super.randomTick"), and the
# block getStateForAge(max) is where that is not a state of its own (the torchflower, whose crop
# has two ages and never says it is grown). BlockInfo::alt of a kCrop: [1] the age and 0x100 for
# the draw, [2] the grown state or 0.
# ...and getBonemealAgeIncrease: 0x200 a third of CropBlock's two to five (BeetrootBlock), 0x400 one (TorchflowerCropBlock).
# GrowingPlantHeadBlock, by class: its body's class, and whose rules canGrowInto and canAttachTo are - "water": it
# grows into a block of water and stands on anything but #cannot_support_kelp (KelpBlock); "air": into air, on anything.
GROWING = {"KelpBlock": ("KelpPlantBlock", "water"), "TwistingVinesBlock": ("TwistingVinesPlantBlock", "air"),
           "WeepingVinesBlock": ("WeepingVinesPlantBlock", "air"), "CaveVinesBlock": ("CaveVinesPlantBlock", "air")}
CROPS = {"CropBlock": (7, False, None, 0), "CarrotBlock": (7, False, None, 0), "PotatoBlock": (7, False, None, 0),
         "BeetrootBlock": (3, True, None, 0x200), "TorchflowerCropBlock": (2, True, "minecraft:torchflower", 0x400)}
BED_RULES = {"BedBlock": ("minecraft:gameplay/bed_rule", "own", "blast"),
             "StrawBedBlock": ("minecraft:gameplay/straw_bed_rule", "foot", "gone")}
# The classes whose onExplosionHit is ported: an explosion that triggers blocks (a burst of wind)
# opens and shuts them (Game::explosion_hit); any other takes them like every block.
EXPLOSION_HIT_PORTED = {"DoorBlock", "TrapDoorBlock", "FenceGateBlock", "AbstractCandleBlock", "LeverBlock", "ButtonBlock",
                        "BellBlock"}
# Ported classes whose blocks have no item: they can be in the world, and nothing places them by
# hand (block_flag::kSettable: what /setblock and /fill may set besides what is placeable).
ITEMLESS_PORTED = {"LiquidBlock", "TallSeagrassBlock", "AttachedStemBlock", "KelpPlantBlock", "TwistingVinesPlantBlock",
                   "WeepingVinesPlantBlock", "CaveVinesPlantBlock", "BambooSaplingBlock", "FlowerPotBlock", "BubbleColumnBlock",
                   "FrostedIceBlock", "CandleCakeBlock", "PistonHeadBlock", "MovingPistonBlock", "FireBlock", "SoulFireBlock",
                   "BigDripleafStemBlock", "NetherPortalBlock", "EndPortalBlock", "EndGatewayBlock"}
# What a plant stands on: VegetationBlock.mayPlaceOn of its class, asked of the state below it
# (canSurvive) - a block tag, the tag a field of the block names ("field:<name>"), or one of the
# rules that ask for more than a tag. gen.py makes each rule a bit a state (state::kSupport)
# and gives the block the bit of its rule (BlockInfo::alt[0]) - of two rules, where the class has
# one for dry land and one for water (alt[0], alt[1]). Of a plant of two blocks it is the lower
# half's rule: the upper one stands on the lower.
PLANT_SUPPORT = {
    "FlowerBlock": "#supports_vegetation",
    "TallGrassBlock": "#supports_vegetation",
    "BushBlock": "#supports_vegetation",
    "FireflyBushBlock": "#supports_vegetation",
    "FlowerBedBlock": "#supports_vegetation",
    "DryVegetationBlock": "#supports_dry_vegetation",
    "ShortDryGrassBlock": "#supports_dry_vegetation",   # (a DryVegetationBlock)
    "TallDryGrassBlock": "#supports_dry_vegetation",
    "AzaleaBlock": "#supports_azalea",
    "NetherSproutsBlock": "#supports_nether_sprouts",
    "NetherFungusBlock": "field:supportBlocks",
    "NetherRootsBlock": "field:supportBlocks",
    # CactusFlowerBlock.mayPlaceOn: #support_override_cactus_flower, or a face that holds a centre.
    "CactusFlowerBlock": "cactus_flower",
    # LeafLitterBlock.canSurvive: isFaceSturdy(UP) of the block below - no tag at all.
    "LeafLitterBlock": "sturdy_top",
    "DoublePlantBlock": "#supports_vegetation",
    "TallFlowerBlock": "#supports_vegetation",
    # TallSeagrassBlock.mayPlaceOn: isFaceSturdy(UP) and not #cannot_support_seagrass.
    "TallSeagrassBlock": "seagrass",
    # SmallDripleafBlock.mayPlaceOn: #supports_small_dripleaf - or, standing in a source of water, #supports_vegetation.
    "SmallDripleafBlock": ("#supports_small_dripleaf", "#supports_vegetation"),
    "SweetBerryBushBlock": "#supports_vegetation",
    "SaplingBlock": "#supports_vegetation",
    # MangrovePropaguleBlock.mayPlaceOn - of one that stands; one that hangs asks the block above (state::kTree).
    "MangrovePropaguleBlock": "#supports_mangrove_propagule",
    "SeagrassBlock": "seagrass",   # (SeagrassBlock.mayPlaceOn: TallSeagrassBlock's)
    "WitherRoseBlock": "#supports_wither_rose",
    "EyeblossomBlock": "#supports_vegetation",   # (a FlowerBlock)
    # BigDripleafBlock / BigDripleafStemBlock.canSurvive: the tag - or more of itself, which the code asks.
    "BigDripleafBlock": "#supports_big_dripleaf",
    "BigDripleafStemBlock": "#supports_big_dripleaf",
}
PLANT_KINDS = ("kPlant", "kSegmented", "kDoublePlant", "kTallSeagrass", "kSmallDripleaf", "kBerryBush", "kSapling", "kPropagule", "kSeagrass",
               "kEyeblossom", "kBigDripleaf", "kBigDripleafStem")
BLOCK_KINDS = ["kPlain", "kChest", "kFurnace", "kCraftingTable", "kTnt", "kPowered", "kSnowy", "kSpreading", "kNylium",
               "kBuddingAmethyst", "kAmethystCluster", "kTorch", "kWallTorch", "kLamp", "kFalling", "kConcretePowder",
               "kSlab", "kStairs", "kFence", "kBars", "kWall", "kLantern", "kMushroom", "kBarrel", "kPlant", "kSegmented",
               "kSign", "kWallSign", "kHangingSign", "kWallHangingSign", "kLiquid", "kSponge", "kWetSponge", "kCake",
               "kGate", "kTrapdoor", "kDoor", "kDoublePlant", "kTallSeagrass", "kSmallDripleaf", "kBed", "kFarmland", "kCrop",
               "kNetherWart", "kStem", "kAttachedStem", "kCarvedPumpkin", "kPumpkin", "kSugarCane", "kCactus", "kGrowHead",
               "kGrowBody", "kBerryBush", "kCocoa", "kVine", "kBambooSapling", "kBamboo", "kSmallMushroom", "kChorusFlower",
               "kChorusPlant", "kSapling", "kPropagule", "kLeaves", "kHangingRoots", "kFlowerPot", "kCoralBlock", "kCoral",
               "kCoralWallFan", "kSeagrass", "kSeaPickle", "kBubbleColumn", "kFrostedIce", "kPowderSnow", "kConduit",
               "kCarpet", "kMossyCarpet", "kLadder", "kLilyPad", "kSnowLayer", "kMultiface", "kHangingMoss", "kPath",
               "kSporeBlossom", "kScaffolding", "kDragonEgg", "kComposter", "kEndPortalFrame", "kRespawnAnchor",
               "kRedstoneOre", "kLight", "kCandle", "kCandleCake", "kWire", "kRedstoneTorch", "kRedstoneWallTorch",
               "kRepeater", "kComparator", "kLever", "kButton", "kObserver", "kPlate", "kWeightedPlate", "kTripwire",
               "kTripwireHook", "kNoteBlock", "kTarget", "kCopperBulb", "kLightningRod", "kDaylightDetector", "kPiston",
               "kPistonHead", "kMovingPiston", "kHopper", "kDropper", "kDispenser", "kRail", "kPoweredRail", "kDetectorRail", "kCrafter",
               "kSkull", "kWallSkull", "kBanner", "kWallBanner", "kShelfMushroom", "kTurtleEgg", "kSnifferEgg", "kFrogspawn",
               "kShelf", "kShulkerBox", "kPitcherCrop", "kGolemStatue", "kDriedGhast", "kSpeleothem", "kCauldron", "kFire",
               "kSoulFire", "kSculkCatalyst", "kEyeblossom", "kBigDripleaf", "kBigDripleafStem", "kDecoratedPot", "kAnvil",
               "kBrushable", "kStonecutter", "kLoom", "kGrindstone", "kSmithingTable", "kCartographyTable", "kChiseledBookshelf",
               "kEnderChest", "kJukebox", "kCampfire", "kBrewingStand", "kLectern", "kPotentSulfur", "kBell", "kBeacon",
               "kVault", "kJigsaw", "kTestBlock", "kTestInstance", "kStructureBlock", "kEnchantingTable", "kBeehive", "kCommandBlock",
               "kSpawner", "kNetherPortal", "kEndPortal", "kEndGateway", "kTrialSpawner", "kCreakingHeart",
               "kSculkSensor", "kSculkShrieker", "kIce", "kIceCrystal", "kBrittleIce"]
# The kinds whose randomTick is ported, and of those the ones whose tick may act whatever stands
# around the block (the others are asked what is around them: state::kSmothers and its like).
_GROWERS = {"kSugarCane", "kCactus", "kGrowHead", "kBerryBush", "kCocoa", "kVine", "kBambooSapling", "kBamboo", "kSmallMushroom",
            "kChorusFlower", "kSapling", "kPropagule", "kLeaves", "kFlowerPot"}
RANDOM_TICK_KINDS = {"kSpreading", "kNylium", "kBuddingAmethyst", "kFarmland", "kCrop", "kNetherWart", "kStem", "kSnowLayer",
                     "kRedstoneOre", "kTurtleEgg", "kPitcherCrop", "kDriedGhast", "kSpeleothem", "kLiquid", "kEyeblossom",
                     "kNetherPortal", "kIce"} | _GROWERS
RANDOM_TICK_ALWAYS = {"kBuddingAmethyst", "kFarmland", "kCrop", "kNetherWart", "kStem", "kSnowLayer", "kRedstoneOre",
                      "kTurtleEgg", "kPitcherCrop", "kDriedGhast", "kSpeleothem", "kLiquid", "kEyeblossom",
                      "kNetherPortal", "kIce"} | _GROWERS
# The ported classes whose randomTick is ChangeOverTimeBlock.changeOverTime (copper), whatever
# else the class is: it weathers into WeatheringCopper.NEXT_BY_BLOCK's block with the same
# properties (BlockInfo::next_stage), and may do so whatever stands around it.
WEATHERING_CLASSES = {"WeatheringCopperFullBlock", "WeatheringCopperSlabBlock", "WeatheringCopperStairBlock",
                      "WeatheringCopperBarsBlock", "WeatheringCopperChainBlock", "WeatheringLanternBlock",
                      "WeatheringCopperGrateBlock", "WeatheringCopperChestBlock", "WeatheringCopperTrapDoorBlock",
                      "WeatheringCopperDoorBlock",   # (a door by its lower half: Game::random_tick)
                      "WeatheringCopperBulbBlock", "WeatheringLightningRodBlock", "WeatheringCopperGolemStatueBlock"}
# Classes whose updateShape only asks for the tick of the water in a waterlogged block
# (ticks.scheduleTick(pos, Fluids.WATER, ...), then super): their dry states carry no kHookShape,
# their wet ones do - Game::update_shape asks for that tick for every wet block, whatever its class.
NO_SHAPE_HOOK = {"SlabBlock", "ChainBlock", "WaterloggedTransparentBlock", "BarrierBlock", "HeavyCoreBlock", "MangroveRootsBlock",
                 "TrapDoorBlock", "ConduitBlock", "LightBlock", "CandleBlock", "LightningRodBlock", "BaseRailBlock", "ShelfBlock",
                 "CopperGolemStatueBlock", "DriedGhastBlock", "DecoratedPotBlock", "EnderChestBlock", "SculkSensorBlock",
                 "CalibratedSculkSensorBlock", "SculkShriekerBlock"}
# Classes whose blocks the general rule of gen.placement_kind would take for plain ones - their hooks are none it asks for - and which are not
# ported yet.
UNPORTED_BLOCKS: set[str] = set()
# Classes whose getSounds says which sounds by the state, and whose placing is heard as the block's own all the
# same: a decorated pot is cracked only as it breaks, which its client hears of the state it is shown.
SOUND_BY_STATE = {"DecoratedPotBlock"}
# What a block that holds water by itself (SimpleWaterloggedBlock) does when a fluid comes to it, or
# is taken from it, is the interface's own - canPlaceLiquid: a source of water; placeLiquid: it is
# waterlogged; pickupBlock: it is dry again - but for the classes that say otherwise, which the
# port knows by name (gen.py finds who declares one of the three, and stops at a new one):
#   SlabBlock     a double slab takes none
#   BarrierBlock  takes and gives water only at the hands of a player in creative mode
#   LiquidBlock   is no SimpleWaterloggedBlock: the fluid's own block, taken whole if it is a source
#   BubbleColumnBlock   the same: a source of water, taken whole
#   PowderSnowBlock     taken whole, into a bucket of its own, and seen to break
#   CandleBlock         a lit one is put out by the water it takes (placeLiquid)
#   DriedGhastBlock     is heard to take it (placeLiquid)
#   CampfireBlock       a lit one is put out by the water it takes, and heard to go out (placeLiquid)
LIQUID_OVERRIDES = {"SlabBlock", "BarrierBlock", "LiquidBlock", "BubbleColumnBlock", "PowderSnowBlock", "CandleBlock",
                    "DriedGhastBlock", "CampfireBlock"}
# SpeleothemBlock, by class: getMaxGrowthLength() - how long a column that hangs grows - and
# getStalactiteLandingSound(), the level event of one that broke where it fell. BlockInfo::alt of a kSpeleothem:
# [0] the block it grows under (its field blockToGrowOn), [1] the length, [2] the event.
SPELEOTHEMS = {"SulfurSpikeBlock": (2, 1052), "PointedDripstoneBlock": (7, 1045), "IcicleBlock": (4, 1055)}

# Blocks whose class overrides randomTick, and the tick is not ported - of a class that is placeable
# by the general rule, or of a ported one: what they would do waits for something else. Named
# here so that a new one stops the generator.
RANDOM_TICK_GAPS: dict[str, str] = {}

# NoteBlockInstrument, in the order of its constants: the values of a note block's `instrument`, and what a state
# is as the block over or under one (the gamedata column `instrument`). The first twenty are played by the block
# under the note block and have a pitch (Type.BASE_BLOCK); the heads work from above it; the last has no sound here.
NOTE_INSTRUMENTS = ["harp", "basedrum", "snare", "hat", "bass", "flute", "bell", "guitar", "chime", "xylophone", "iron_xylophone",
                    "cow_bell", "didgeridoo", "bit", "banjo", "pling", "trumpet", "trumpet_exposed", "trumpet_oxidized",
                    "trumpet_weathered", "zombie", "skeleton", "creeper", "dragon", "wither_skeleton", "piglin", "custom_head"]
NOTE_BASE_INSTRUMENTS = 20
# Property layouts the C++ side computes states from: block -> [(property, values in order)].
# state = first_state + sum(value index * stride); gen.py emits the strides and checks the orders.
_CLUSTER = [("facing", ["north", "east", "south", "west", "up", "down"]), ("waterlogged", ["true", "false"])]
_WALL_TORCH = [("facing", ["north", "south", "west", "east"])]
STATE_LAYOUTS = {
    "minecraft:big_dripleaf": [("facing", ["north", "south", "west", "east"]), ("tilt", ["none", "unstable", "partial", "full"]),
                               ("waterlogged", ["true", "false"])],
    "minecraft:big_dripleaf_stem": [("facing", ["north", "south", "west", "east"]), ("waterlogged", ["true", "false"])],
    "minecraft:decorated_pot": [("cracked", ["true", "false"]), ("facing", ["north", "south", "west", "east"]),
                                ("waterlogged", ["true", "false"])],
    "minecraft:barrel": [("facing", ["north", "east", "south", "west", "up", "down"]), ("open", ["true", "false"])],
    "minecraft:tnt": [("unstable", ["true", "false"])],
    "minecraft:redstone_lamp": [("lit", ["true", "false"])],
    "minecraft:wall_torch": _WALL_TORCH,
    "minecraft:soul_wall_torch": _WALL_TORCH,
    "minecraft:copper_wall_torch": _WALL_TORCH,
    "minecraft:small_amethyst_bud": _CLUSTER,
    "minecraft:medium_amethyst_bud": _CLUSTER,
    "minecraft:large_amethyst_bud": _CLUSTER,
    "minecraft:amethyst_cluster": _CLUSTER,
    "minecraft:ice_crystal": _CLUSTER,
    "minecraft:bubble_column": [("drag", ["true", "false"])],
    "minecraft:fire": [("age", [str(i) for i in range(16)]), ("east", ["true", "false"]), ("north", ["true", "false"]),
                       ("south", ["true", "false"]), ("up", ["true", "false"]), ("west", ["true", "false"])],
    "minecraft:sculk_catalyst": [("bloom", ["true", "false"])],
    # (Whose two are laid out alike, but for the way the second is turned: gen_game.STATE_LAYOUTS has both.)
    "minecraft:sculk_sensor": [("power", [str(i) for i in range(16)]), ("sculk_sensor_phase", ["inactive", "active", "cooldown"]),
                               ("waterlogged", ["true", "false"])],
    "minecraft:calibrated_sculk_sensor": [("facing", ["north", "south", "west", "east"]), ("power", [str(i) for i in range(16)]),
                                          ("sculk_sensor_phase", ["inactive", "active", "cooldown"]),
                                          ("waterlogged", ["true", "false"])],
    "minecraft:sculk_shrieker": [("can_summon", ["true", "false"]), ("shrieking", ["true", "false"]),
                                 ("waterlogged", ["true", "false"])],
    "minecraft:frosted_ice": [("age", ["0", "1", "2", "3"])],
    "minecraft:snow": [("layers", ["1", "2", "3", "4", "5", "6", "7", "8"])],
    # (LivingEntity.trapdoorUsableAsLadder: an open trapdoor over a ladder that hangs as it does)
    "minecraft:ladder": [("facing", ["north", "south", "west", "east"]), ("waterlogged", ["true", "false"])],
    "minecraft:redstone_wire": [("east", ["up", "side", "none"]), ("north", ["up", "side", "none"]),
                                ("power", [str(i) for i in range(16)]), ("south", ["up", "side", "none"]),
                                ("west", ["up", "side", "none"])],
    "minecraft:redstone_torch": [("lit", ["true", "false"])],
    "minecraft:redstone_wall_torch": [("facing", ["north", "south", "west", "east"]), ("lit", ["true", "false"])],
    "minecraft:repeater": [("delay", ["1", "2", "3", "4"]), ("facing", ["north", "south", "west", "east"]),
                           ("locked", ["true", "false"]), ("powered", ["true", "false"])],
    "minecraft:lever": [("face", ["floor", "wall", "ceiling"]), ("facing", ["north", "south", "west", "east"]),
                        ("powered", ["true", "false"])],
    "minecraft:observer": [("facing", ["north", "east", "south", "west", "up", "down"]), ("powered", ["true", "false"])],
    "minecraft:piston_head": [("facing", ["north", "east", "south", "west", "up", "down"]), ("short", ["true", "false"]),
                              ("type", ["normal", "sticky"])],
    "minecraft:moving_piston": [("facing", ["north", "east", "south", "west", "up", "down"]), ("type", ["normal", "sticky"])],
    "minecraft:hopper": [("enabled", ["true", "false"]), ("facing", ["down", "north", "south", "west", "east"])],
    "minecraft:crafter": [("crafting", ["true", "false"]),
                          ("orientation", ["down_east", "down_north", "down_south", "down_west", "up_east", "up_north", "up_south",
                                           "up_west", "west_up", "east_up", "north_up", "south_up"]),
                          ("triggered", ["true", "false"])],
    "minecraft:comparator": [("facing", ["north", "south", "west", "east"]), ("mode", ["compare", "subtract"]),
                             ("powered", ["true", "false"])],
    "minecraft:tripwire": [("attached", ["true", "false"]), ("disarmed", ["true", "false"]), ("east", ["true", "false"]),
                           ("north", ["true", "false"]), ("powered", ["true", "false"]), ("south", ["true", "false"]),
                           ("west", ["true", "false"])],
    "minecraft:tripwire_hook": [("attached", ["true", "false"]), ("facing", ["north", "south", "west", "east"]),
                                ("powered", ["true", "false"])],
    "minecraft:target": [("power", [str(i) for i in range(16)])],
    "minecraft:grindstone": [("face", ["floor", "wall", "ceiling"]), ("facing", ["north", "south", "west", "east"])],
    "minecraft:daylight_detector": [("inverted", ["true", "false"]), ("power", [str(i) for i in range(16)])],
    "minecraft:shelf_mushroom": [("age", ["0", "1"]), ("facing", ["north", "south", "west", "east"])],
    "minecraft:turtle_egg": [("eggs", ["1", "2", "3", "4"]), ("hatch", ["0", "1", "2"])],
    "minecraft:sniffer_egg": [("hatch", ["0", "1", "2"])],
    "minecraft:pitcher_crop": [("age", ["0", "1", "2", "3", "4"]), ("half", ["upper", "lower"])],
    "minecraft:dried_ghast": [("facing", ["north", "south", "west", "east"]), ("hydration", ["0", "1", "2", "3"]),
                              ("waterlogged", ["true", "false"])],
    # SpeleothemBlock's: the sulfur spike and - which a spike beside one asks about (#speleothems) - the pointed dripstone
    # ...and the icicle, whose `attached` comes ahead of what the class has.
    "minecraft:icicle": [("attached", ["true", "false"]), ("thickness", ["tip_merge", "tip", "frustum", "middle", "base"]),
                         ("vertical_direction", ["up", "down"]), ("waterlogged", ["true", "false"])],
    "minecraft:sulfur_spike": [("thickness", ["tip_merge", "tip", "frustum", "middle", "base"]),
                               ("vertical_direction", ["up", "down"]), ("waterlogged", ["true", "false"])],
    "minecraft:pointed_dripstone": [("thickness", ["tip_merge", "tip", "frustum", "middle", "base"]),
                                    ("vertical_direction", ["up", "down"]), ("waterlogged", ["true", "false"])],
    "minecraft:note_block": [("instrument", NOTE_INSTRUMENTS), ("note", [str(i) for i in range(25)]), ("powered", ["true", "false"])],
    "minecraft:potent_sulfur": [("potent_sulfur_state", ["dry", "wet", "dormant", "erupting", "continuous"])],
    "minecraft:structure_block": [("mode", ["save", "load", "corner", "data"])],
    "minecraft:vault": [("facing", ["north", "south", "west", "east"]), ("ominous", ["true", "false"]),
                        ("vault_state", ["inactive", "active", "unlocking", "ejecting"])],
    "minecraft:trial_spawner": [("ominous", ["true", "false"]),
                                ("trial_spawner_state", ["inactive", "waiting_for_players", "active", "waiting_for_reward_ejection",
                                                         "ejecting_reward", "cooldown"])],
    "minecraft:test_block": [("mode", ["start", "log", "fail", "accept"])],
    "minecraft:jigsaw": [("orientation", ["down_east", "down_north", "down_south", "down_west", "up_east", "up_north", "up_south",
                                          "up_west", "west_up", "east_up", "north_up", "south_up"])],
    "minecraft:bell": [("attachment", ["floor", "ceiling", "single_wall", "double_wall"]),
                       ("facing", ["north", "south", "west", "east"]), ("powered", ["true", "false"])],
    "minecraft:creaking_heart": [("axis", ["x", "y", "z"]), ("creaking_heart_state", ["uprooted", "dormant", "awake"]),
                                 ("natural", ["true", "false"])],
}
# The same for whole families: props::<name> has the strides (no kFirst: BlockInfo::first_state),
# and every block whose own class is one of the classes has exactly this layout.
_WET = ("waterlogged", ["true", "false"])
_BOOL = ["true", "false"]
_SIDE = ["none", "low", "tall"]
_HORIZONTAL = ["north", "south", "west", "east"]
_FOUR = ["1", "2", "3", "4"]
_SIXTEEN = [str(i) for i in range(16)]
FAMILY_LAYOUTS = {
    "chest": ({"ChestBlock", "CopperChestBlock", "WeatheringCopperChestBlock", "TrappedChestBlock"},
              [("facing", _HORIZONTAL), ("type", ["single", "left", "right"]), _WET]),
    "furnace": ({"FurnaceBlock", "SmokerBlock", "BlastFurnaceBlock"}, [("facing", _HORIZONTAL), ("lit", _BOOL)]),
    "flower_bed": ({"FlowerBedBlock"}, [("facing", _HORIZONTAL), ("flower_amount", _FOUR)]),
    "leaf_litter": ({"LeafLitterBlock"}, [("facing", _HORIZONTAL), ("segment_amount", _FOUR)]),
    "slab": ({"SlabBlock", "WeatheringCopperSlabBlock"}, [("type", ["top", "bottom", "double"]), _WET]),
    "stairs": ({"StairBlock", "WeatheringCopperStairBlock"},
               [("facing", ["north", "south", "west", "east"]), ("half", ["top", "bottom"]),
                ("shape", ["straight", "inner_left", "inner_right", "outer_left", "outer_right"]), _WET]),
    "cross": ({"FenceBlock", "IronBarsBlock", "StainedGlassPaneBlock", "WeatheringCopperBarsBlock"},
              [("east", _BOOL), ("north", _BOOL), ("south", _BOOL), _WET, ("west", _BOOL)]),
    "wall": ({"WallBlock"}, [("east", _SIDE), ("north", _SIDE), ("south", _SIDE), ("up", _BOOL), _WET, ("west", _SIDE)]),
    "horizontal": ({"GlazedTerracottaBlock", "CarvedPumpkinBlock", "AttachedStemBlock", "WallBannerBlock"},
                   [("facing", ["north", "south", "west", "east"])]),
    "skull": ({"SkullBlock", "PlayerHeadBlock", "WitherSkullBlock"}, [("powered", _BOOL), ("rotation", _SIXTEEN)]),
    "wall_skull": ({"WallSkullBlock", "PiglinWallSkullBlock", "PlayerWallHeadBlock", "WitherWallSkullBlock"},
                   [("facing", _HORIZONTAL), ("powered", _BOOL)]),
    "banner": ({"BannerBlock"}, [("rotation", _SIXTEEN)]),
    "shulker_box": ({"ShulkerBoxBlock"}, [("facing", ["north", "east", "south", "west", "up", "down"])]),
    "shelf": ({"ShelfBlock"}, [("facing", _HORIZONTAL), ("powered", _BOOL),
                               ("side_chain", ["unconnected", "right", "center", "left"]), _WET]),
    "chiseled_bookshelf": ({"ChiseledBookShelfBlock"}, [("facing", _HORIZONTAL)] +
                           [(f"slot_{i}_occupied", _BOOL) for i in range(6)]),
    "ender_chest": ({"EnderChestBlock"}, [("facing", _HORIZONTAL), _WET]),
    "jukebox": ({"JukeboxBlock"}, [("has_record", _BOOL), ("playlist_mode", _BOOL)]),
    "brewing_stand": ({"BrewingStandBlock"}, [(f"has_bottle_{i}", _BOOL) for i in range(3)]),
    "lectern": ({"LecternBlock"}, [("facing", _HORIZONTAL), ("has_book", _BOOL), ("powered", _BOOL)]),
    "campfire": ({"CampfireBlock"}, [("facing", _HORIZONTAL), ("lit", _BOOL), ("signal_fire", _BOOL), _WET]),
    "chain": ({"ChainBlock", "WeatheringCopperChainBlock"}, [("axis", ["x", "y", "z"]), _WET]),
    "lantern": ({"LanternBlock", "WeatheringLanternBlock"}, [("hanging", _BOOL), _WET]),
    "end_rod": ({"EndRodBlock"}, [("facing", ["north", "east", "south", "west", "up", "down"])]),
    "waterlogged": ({"WaterloggedTransparentBlock", "WeatheringCopperGrateBlock", "BarrierBlock", "HeavyCoreBlock",
                     "MangroveRootsBlock", "HangingRootsBlock", "BaseCoralPlantBlock", "CoralPlantBlock", "BaseCoralFanBlock",
                     "CoralFanBlock", "ConduitBlock"}, [_WET]),
    "coral_wall_fan": ({"BaseCoralWallFanBlock", "CoralWallFanBlock"}, [("facing", _HORIZONTAL), _WET]),
    "sea_pickle": ({"SeaPickleBlock"}, [("pickles", _FOUR), _WET]),
    "multiface": ({"MultifaceBlock", "GlowLichenBlock", "SculkVeinBlock"},
                  [("down", _BOOL), ("east", _BOOL), ("north", _BOOL), ("south", _BOOL), ("up", _BOOL), _WET, ("west", _BOOL)]),
    "mossy_carpet": ({"MossyCarpetBlock"}, [("bottom", _BOOL), ("east", _SIDE), ("north", _SIDE), ("south", _SIDE), ("west", _SIDE)]),
    "hanging_moss": ({"HangingMossBlock"}, [("tip", _BOOL)]),
    "scaffolding": ({"ScaffoldingBlock"}, [("bottom", _BOOL), ("distance", [str(i) for i in range(8)]), _WET]),
    "composter": ({"ComposterBlock"}, [("level", [str(i) for i in range(9)])]),
    "layered_cauldron": ({"LayeredCauldronBlock"}, [("level", ["1", "2", "3"])]),
    "end_portal_frame": ({"EndPortalFrameBlock"}, [("eye", _BOOL), ("facing", _HORIZONTAL)]),
    "nether_portal": ({"NetherPortalBlock"}, [("axis", ["x", "z"])]),
    "respawn_anchor": ({"RespawnAnchorBlock"}, [("charges", [str(i) for i in range(5)])]),
    "redstone_ore": ({"RedStoneOreBlock"}, [("lit", _BOOL)]),
    "light": ({"LightBlock"}, [("level", _SIXTEEN), _WET]),
    "candle": ({"CandleBlock"}, [("candles", _FOUR), ("lit", _BOOL), _WET]),
    "candle_cake": ({"CandleCakeBlock"}, [("lit", _BOOL)]),
    "mushroom": ({"HugeMushroomBlock"}, [("down", _BOOL), ("east", _BOOL), ("north", _BOOL), ("south", _BOOL), ("up", _BOOL),
                                         ("west", _BOOL)]),
    "sign": ({"StandingSignBlock"}, [("rotation", _SIXTEEN), _WET]),
    "wall_sign": ({"WallSignBlock", "WallHangingSignBlock"}, [("facing", _HORIZONTAL), _WET]),
    "hanging_sign": ({"CeilingHangingSignBlock"}, [("attached", _BOOL), ("rotation", _SIXTEEN), _WET]),
    "gate": ({"FenceGateBlock"}, [("facing", _HORIZONTAL), ("in_wall", _BOOL), ("open", _BOOL), ("powered", _BOOL)]),
    "trapdoor": ({"TrapDoorBlock", "WeatheringCopperTrapDoorBlock"},
                 [("facing", _HORIZONTAL), ("half", ["top", "bottom"]), ("open", _BOOL), ("powered", _BOOL), _WET]),
    "door": ({"DoorBlock", "WeatheringCopperDoorBlock"},
             [("facing", _HORIZONTAL), ("half", ["upper", "lower"]), ("hinge", ["left", "right"]), ("open", _BOOL),
              ("powered", _BOOL)]),
    "cocoa": ({"CocoaBlock"}, [("age", ["0", "1", "2"]), ("facing", ["north", "south", "west", "east"])]),
    "vine": ({"VineBlock"}, [("east", _BOOL), ("north", _BOOL), ("south", _BOOL), ("up", _BOOL), ("west", _BOOL)]),
    "bamboo": ({"BambooStalkBlock"}, [("age", ["0", "1"]), ("leaves", ["none", "small", "large"]), ("stage", ["0", "1"])]),
    "chorus_plant": ({"ChorusPlantBlock"}, [("down", _BOOL), ("east", _BOOL), ("north", _BOOL), ("south", _BOOL), ("up", _BOOL),
                                            ("west", _BOOL)]),
    "double_plant": ({"DoublePlantBlock", "TallFlowerBlock", "TallSeagrassBlock"}, [("half", ["upper", "lower"])]),
    "golem_statue": ({"CopperGolemStatueBlock", "WeatheringCopperGolemStatueBlock"},
                     [("copper_golem_pose", ["standing", "sitting", "running", "star"]), ("facing", _HORIZONTAL), _WET]),
    "small_dripleaf": ({"SmallDripleafBlock"}, [("facing", _HORIZONTAL), ("half", ["upper", "lower"]), _WET]),
    "sapling": ({"SaplingBlock"}, [("stage", ["0", "1"])]),
    "propagule": ({"MangrovePropaguleBlock"}, [("age", ["0", "1", "2", "3", "4"]), ("hanging", _BOOL), ("stage", ["0", "1"]), _WET]),
    "leaves": ({"LeavesBlock", "TintedParticleLeavesBlock", "UntintedParticleLeavesBlock", "MangroveLeavesBlock"},
               [("distance", ["1", "2", "3", "4", "5", "6", "7"]), ("persistent", _BOOL), _WET]),
    "bed": ({"BedBlock", "StrawBedBlock"}, [("facing", _HORIZONTAL), ("occupied", _BOOL), ("part", ["head", "foot"])]),
    "button": ({"ButtonBlock"}, [("face", ["floor", "wall", "ceiling"]), ("facing", _HORIZONTAL), ("powered", _BOOL)]),
    "plate": ({"PressurePlateBlock"}, [("powered", _BOOL)]),
    "dispenser": ({"DispenserBlock", "DropperBlock"},
                  [("facing", ["north", "east", "south", "west", "up", "down"]), ("triggered", _BOOL)]),
    "piston": ({"PistonBaseBlock"}, [("extended", _BOOL), ("facing", ["north", "east", "south", "west", "up", "down"])]),
    "weighted_plate": ({"WeightedPressurePlateBlock"}, [("power", _SIXTEEN)]),
    "rail": ({"RailBlock"}, [("shape", ["north_south", "east_west", "ascending_east", "ascending_west", "ascending_north",
                                        "ascending_south", "south_east", "south_west", "north_west", "north_east"]), _WET]),
    "powered_rail": ({"PoweredRailBlock", "DetectorRailBlock"},
                     [("powered", _BOOL), ("shape", ["north_south", "east_west", "ascending_east", "ascending_west",
                                                     "ascending_north", "ascending_south"]), _WET]),
    "copper_bulb": ({"CopperBulbBlock", "WeatheringCopperBulbBlock"}, [("lit", _BOOL), ("powered", _BOOL)]),
    "lightning_rod": ({"LightningRodBlock", "WeatheringLightningRodBlock"},
                      [("facing", ["north", "east", "south", "west", "up", "down"]), ("powered", _BOOL), _WET]),
}

# ---- redstone signals: what a state gives, as tables (state::kSignalRow -> kSignalRows; server/redstone/signals.cpp).
# A block's answer to BlockState.getSignal(level, pos, direction) and getDirectSignal is its class's - the classes
# that declare ownSignal, getSignal and getDirectSignal for it (gamedata's hooks), read in the jar and written
# here as a function of the state's properties: (own, weak, strong), weak and strong a predicate of the
# direction asked about (Direction's names). None: it asks the level too (dust its connections, a comparator and a
# trapped chest their block entity) - the code answers (kSignalDynamic). A block whose class is not ported gives
# nothing, as it does nothing else; a ported class whose three are not listed stops the generator.
_DIRECTIONS = ["down", "up", "north", "south", "west", "east"]


def _attached_to(p):   # FaceAttachedHorizontalDirectionalBlock.getConnectedDirection
    return {"ceiling": "down", "floor": "up"}.get(p["face"], p["facing"])


def _fifteen(p, name="powered"):
    return 15 if p[name] == "true" else 0


SIGNALS = {
    # (ownSignal, getSignal, getDirectSignal) -> props -> (own, weak(direction), strong(direction))
    ("PoweredBlock", None, None): lambda p: (15, lambda d: True, lambda d: False),
    ("LeverBlock", None, "LeverBlock"): lambda p: (_fifteen(p), lambda d: True, lambda d: d == _attached_to(p)),
    ("ButtonBlock", None, "ButtonBlock"): lambda p: (_fifteen(p), lambda d: True, lambda d: d == _attached_to(p)),
    # RedstoneTorchBlock.getSignal: every way but up; getDirectSignal: down, what getSignal says of down.
    ("RedstoneTorchBlock", "RedstoneTorchBlock", "RedstoneTorchBlock"):
        lambda p: (_fifteen(p, "lit"), lambda d: d != "up", lambda d: d == "down"),
    # RedstoneWallTorchBlock.getSignal: every way but the one it faces.
    ("RedstoneTorchBlock", "RedstoneWallTorchBlock", "RedstoneTorchBlock"):
        lambda p: (_fifteen(p, "lit"), lambda d: d != p["facing"], lambda d: d == "down"),
    # DiodeBlock: out of its front, weak and strong alike - what a repeater gives is 15 (getOutputSignal).
    ("DiodeBlock", "DiodeBlock", "DiodeBlock"): lambda p: (_fifteen(p), lambda d: d == p["facing"], lambda d: d == p["facing"]),
    ("ObserverBlock", "ObserverBlock", "ObserverBlock"):
        lambda p: (_fifteen(p), lambda d: d == p["facing"], lambda d: d == p["facing"]),
    ("RedstoneWireBlock", "RedstoneWireBlock", "RedstoneWireBlock"): None,
    # BasePressurePlateBlock: every way, and strongly into what it lies on. Its power is `powered`, or `power`.
    ("BasePressurePlateBlock", None, "BasePressurePlateBlock"):
        lambda p: (int(p["power"]) if "power" in p else _fifteen(p), lambda d: True, lambda d: d == "up"),
    ("TripWireHookBlock", None, "TripWireHookBlock"): lambda p: (_fifteen(p), lambda d: True, lambda d: d == p["facing"]),
    ("TargetBlock", None, None): lambda p: (int(p["power"]), lambda d: True, lambda d: False),
    ("DaylightDetectorBlock", None, None): lambda p: (int(p["power"]), lambda d: True, lambda d: False),
    ("LightningRodBlock", None, "LightningRodBlock"): lambda p: (_fifteen(p), lambda d: True, lambda d: d == p["facing"]),
    # DetectorRailBlock: every way, and strongly into what it lies on.
    ("DetectorRailBlock", None, "DetectorRailBlock"): lambda p: (_fifteen(p), lambda d: True, lambda d: d == "up"),
    # TrappedChestBlock: by how many have it open (its block entity's) - upwards strongly too.
    ("TrappedChestBlock", None, "TrappedChestBlock"): None,
    # JukeboxBlock: fifteen every way while its song plays (its block entity's).
    ("JukeboxBlock", None, None): None,
    # TestBlock: fifteen every way from one that starts, while its block entity is powered.
    ("TestBlock", None, None): None,
    # LecternBlock: every way while a page turns, and strongly into the block under it.
    ("LecternBlock", None, "LecternBlock"): lambda p: (_fifteen(p), lambda d: True, lambda d: d == "up"),
    # SculkSensorBlock: its power every way, and strongly into what it stands on.
    ("SculkSensorBlock", None, "SculkSensorBlock"): lambda p: (int(p["power"]), lambda d: True, lambda d: d == "up"),
    # CalibratedSculkSensorBlock.getSignal: "direction != state.getValue(FACING) ? super.ownSignal(...) : 0"
    ("SculkSensorBlock", "CalibratedSculkSensorBlock", "SculkSensorBlock"):
        lambda p: (int(p["power"]), lambda d: d != p["facing"], lambda d: d == "up"),
}
# ...and the classes whose answer is the code's though their hooks are a listed tuple's (ComparatorBlock.getOutputSignal).
SIGNALS_DYNAMIC = {"ComparatorBlock"}
# BlockBehaviour.shouldRedstoneWireConnectTo(state, level, pos, direction), by the class that declares it: props ->
# the directions it says yes to (a wire asks about a block beside it with the direction towards it, and about the
# block over or under that one with none: "none"). BlockBehaviour's own: a signal source, and a direction.
WIRE_CONNECTS = {
    "RedstoneWireBlock": lambda p: {"none", "north", "south", "west", "east"},
    "RepeaterBlock": lambda p: {p["facing"], {"north": "south", "south": "north", "west": "east", "east": "west"}[p["facing"]]},
    "ObserverBlock": lambda p: {p["facing"]},
}

# Sounds and particles the server sends by id (static registries: sound_event, particle_type).
SOUNDS = ["ui.stonecutter.take_result", "ui.loom.take_result", "ui.cartography_table.take_result",   # (server/blocks/stations.cpp)
          "block.piston.extend", "block.piston.contract", "block.comparator.click", "block.tripwire.click_on", "block.tripwire.click_off", "block.tripwire.attach",
          "block.tripwire.detach", "block.copper_bulb.turn_on", "block.copper_bulb.turn_off",
          "block.stone_pressure_plate.click_on", "block.wooden_pressure_plate.click_off", "block.note_block.harp",
          "block.lever.click", "block.stone_button.click_on", "block.wooden_button.click_off",   # (a button's are its BlockInfo::alt)
          "block.shulker_box.open", "block.shulker_box.close",
          "block.shelf.activate", "block.shelf.deactivate", "block.shelf.take_item", "block.shelf.single_swap",
          "block.shelf.place_item", "block.shelf.multi_swap",
          "block.composter.empty", "block.composter.ready", "block.respawn_anchor.charge", "block.candle.extinguish",
          "block.cake.add_candle", "item.flintandsteel.use", "item.firecharge.use",
          "block.decorated_pot.insert", "block.decorated_pot.insert_fail",
          "item.brush.brushing.generic",      # (a brush on what is no BrushableBlock: its own sound is a field of the block)
          "block.eyeblossom.open", "block.eyeblossom.close", "block.big_dripleaf.tilt_down", "block.big_dripleaf.tilt_up",
          "block.eyeblossom.open_long", "block.eyeblossom.close_long",    # (an eyeblossom in a pot, as the day turns)
          "entity.silverfish.hurt", "entity.breeze.wind_burst",     # (what the effects of the dead and the hurt are heard by)
          "block.chest.open", "block.chest.close", "entity.tnt.primed", "entity.generic.explode", "entity.item.pickup",
          # (what is hurt and what dies: the server takes these from gen_damage's tables, the tests name them)
          "entity.player.hurt", "entity.player.hurt_on_fire", "entity.player.hurt_drown", "entity.player.death",
          "entity.player.small_fall", "entity.player.big_fall", "entity.generic.small_fall", "entity.generic.big_fall",
          "entity.pig.hurt", "entity.pig.death", "entity.zombie.hurt", "entity.zombie.death", "entity.silverfish.death",
          # (what a mob says now and then: gen_mobs has them by type, the tests' client sets them apart)
          "entity.pig.ambient", "entity.cow.ambient",
          "entity.armor_stand.break", "block.barrel.open", "block.barrel.close", "block.copper_chest.open",
          "block.sponge.absorb", "block.wet_sponge.dries", "block.glass.place", "block.pumpkin.carve",
          "block.sweet_berry_bush.pick_berries", "block.cave_vines.pick_berries",
          "block.copper_chest.close", "block.copper_chest_weathered.open", "block.copper_chest_weathered.close",
          "block.copper_chest_oxidized.open", "block.copper_chest_oxidized.close", "block.chest.locked",
          "item.lead.tied", "item.lead.untied", "item.lead.break", "item.shears.snip",
          "item.dye.use", "item.ink_sac.use", "item.glow_ink_sac.use", "item.honeycomb.wax_on",
          "item.axe.strip", "item.axe.scrape", "item.axe.wax_off", "block.sign.waxed_interact_fail",
          "entity.generic.splash", "entity.hostile.splash", "entity.axolotl.splash", "entity.generic.extinguish_fire",
          "entity.generic.burn", "item.bucket.fill", "item.bucket.empty", "item.bucket.fill_lava", "item.bucket.empty_lava",
          "item.bucket.fill_powder_snow", "item.bucket.empty_powder_snow", "item.bottle.fill", "item.bottle.empty",
          "block.conduit.activate", "block.conduit.deactivate", "block.conduit.ambient", "block.conduit.ambient.short",
          "block.conduit.attack.target",
          "block.fire.extinguish",
          # (eating: the sound of a consumable is its row's, gen_food; these are the game's own and the tests')
          "entity.generic.eat", "entity.player.burp", "item.chorus_fruit.teleport", "item.honey_bottle.drink",
          "entity.generic.drink",
          # (a hit: Player.attack's own; a weapon's are its components', gen_combat)
          "entity.player.attack.strong", "entity.player.attack.weak", "entity.player.attack.crit",
          "entity.player.attack.knockback", "entity.player.attack.sweep", "entity.player.attack.nodamage",
          "item.mace.smash_air", "item.mace.smash_ground", "item.mace.smash_ground_heavy", "enchant.thorns.hit",
          "item.armor.equip_iron", "entity.wind_charge.wind_burst", "entity.wind_charge.throw", "item.spear.hit", "item.spear.attack", "item.spear.use",
          "item.spear.lunge_1", "item.shield.block", "item.shield.break",
          # (what opens sounds as its BlockSetType or WoodType says - BlockInfo::alt; the tests name these)
          "block.fence_gate.open", "block.fence_gate.close", "block.wooden_trapdoor.open", "block.wooden_trapdoor.close",
          "block.iron_trapdoor.open", "block.wooden_door.open", "block.wooden_door.close", "block.copper_door.open",
          "block.straw_bed.break_leave",   # (what is worn sounds as its EQUIPPABLE says: the tests name this one)
          # (experience: a level that is heard; what an orb sounds like as it is taken is its taker's client's own)
          "entity.player.levelup", "entity.experience_orb.pickup",
          # (what flies: thrown, shot, where it hits; who a pearl takes with it)
          "entity.arrow.hit", "entity.arrow.shoot", "entity.snowball.throw", "entity.egg.throw", "entity.ender_pearl.throw",
          "entity.player.teleport", "entity.breeze.deflect", "block.amethyst_block.chime",
          "entity.splash_potion.throw", "entity.lingering_potion.throw", "entity.experience_bottle.throw",
          "item.bottle.fill_dragonbreath",
          # (a fishing rod - server/entities/fishing.cpp)
          "entity.fishing_bobber.throw", "entity.fishing_bobber.retrieve", "entity.fishing_bobber.splash",
          # (a trident - server/entities/tridents.cpp -: what riptide and channeling sound like is their tables', gen_combat; the
          # tests name these two)
          "item.trident.throw", "item.trident.hit", "item.trident.hit_ground", "item.trident.return", "item.trident.riptide_3",
          "item.trident.thunder",
          # (a crossbow - server/items/ranged_weapons.cpp -: what quick charge has in the place of the first is its table's)
          "item.crossbow.loading_start", "item.crossbow.loading_middle", "item.crossbow.loading_end", "item.crossbow.shoot",
          "item.crossbow.hit", "entity.firework_rocket.launch",
          "entity.ender_eye.launch", "entity.ender_eye.death",   # (server/entities/ender_eyes.cpp)
          # (eggs, and what a shelf mushroom sounds like under what lands on it)
          "entity.turtle.egg_break", "entity.turtle.egg_crack", "entity.turtle.egg_hatch", "block.sniffer_egg.crack",
          "block.sniffer_egg.hatch", "block.frogspawn.hatch", "block.shelf_mushroom.bounce",
          # (the copper golem's statue, the dried ghast)
          "entity.copper_golem_become_statue", "entity.copper_golem.spawn", "block.dried_ghast.transition",
          "block.dried_ghast.place", "block.dried_ghast.place_in_water", "entity.ghastling.spawn",
          # (the sculk catalyst and what spreads from it; what grows there sounds as its block is placed)
          "block.sculk_catalyst.bloom", "block.sculk.spread", "block.sculk_sensor.place", "block.sculk_shrieker.place",
          # (a sensor that has heard something, and has it behind it; the amethyst beside it; what answers a shriek)
          "block.sculk_sensor.clicking", "block.sculk_sensor.clicking_stop", "block.amethyst_block.resonate",
          "entity.warden.nearby_close", "entity.warden.nearby_closer",
          "entity.warden.nearby_closest", "entity.warden.listening_angry", "entity.warden.agitated",
          # (the chiseled bookshelf, the ender chest's lid)
          "block.chiseled_bookshelf.insert", "block.chiseled_bookshelf.insert.enchanted", "block.chiseled_bookshelf.pickup",
          "block.chiseled_bookshelf.pickup.enchanted", "block.ender_chest.open", "block.ender_chest.close",
          # (a book laid on a lectern)
          "item.book.put",
          # (what goes into a bundle and comes out of it - server/items/bundles.cpp)
          "item.bundle.insert", "item.bundle.insert_fail", "item.bundle.remove_one", "item.bundle.drop_contents",
          # (a compass on a lodestone, a spyglass raised and lowered; what a horn sounds like is its instrument's, gen_food: the
          # tests name the first)
          "item.lodestone_compass.lock", "item.spyglass.use", "item.spyglass.stop_using", "item.goat_horn.sound.0",
          # (the farm animals: what a hand does to one - server/mobs/mob_animals.cpp - and what the tests hear of them)
          "entity.cow.milk", "entity.sheep.shear", "entity.sheep.ambient", "entity.mooshroom.shear", "entity.mooshroom.milk", "entity.mooshroom.convert",
          "entity.chicken.egg", "entity.chicken.ambient", "entity.baby_chicken.ambient", "entity.pig.eat",
          "item.golden_dandelion.use", "item.golden_dandelion.unuse",
          # (the monsters - server/mobs/mob_monsters.cpp - and what the tests hear of them)
          "entity.creeper.primed", "entity.skeleton.shoot", "entity.zombie.ambient", "entity.skeleton.ambient",
          "entity.spider.ambient", "entity.bogged.shear",
          # (an enderman - server/mobs/mob_enderman.cpp)
          "entity.enderman.teleport", "entity.enderman.scream", "entity.enderman.ambient",
          "entity.ender_dragon.ambient", "entity.ender_dragon.hurt",  # (server/end/dragon.cpp, and what the tests hear of it)
          "entity.shulker.ambient", "entity.shulker.open", "entity.shulker.close", "entity.shulker.shoot", "entity.shulker.teleport",
          "entity.shulker.hurt", "entity.shulker.hurt_closed", "entity.shulker_bullet.hit", "entity.shulker_bullet.hurt",
          # (the mobs that think with a Brain - server/mobs/mob_armadillo.cpp, server/mobs/mob_hoglins.cpp)
          "entity.armadillo.eat", "entity.armadillo.hurt_reduced", "entity.armadillo.ambient", "entity.armadillo.roll",
          "entity.armadillo.land", "entity.armadillo.scute_drop", "entity.armadillo.unroll_finish", "entity.armadillo.peek",
          "entity.armadillo.unroll_start", "entity.armadillo.brush", "entity.zoglin.ambient", "entity.zoglin.angry",
          "entity.zoglin.attack",
          # (potent sulfur's geyser as it starts; the bell; the beacon; the vault)
          "block.potent_sulfur.geyser_eruption", "block.potent_sulfur.geyser_continuous_eruption", "block.bell.use", "block.bell.resonate", "event.raid.horn",
          "block.beacon.activate", "block.beacon.ambient", "block.beacon.deactivate", "block.beacon.power_select",
          "block.vault.insert_item", "block.vault.insert_item_fail", "block.vault.reject_rewarded_player",
          "block.vault.open_shutter", "block.vault.close_shutter", "block.vault.eject_item",
          "block.trial_spawner.open_shutter", "block.trial_spawner.close_shutter", "block.trial_spawner.spawn_item_begin",
          "block.trial_spawner.about_to_spawn_item",
          # (the enchanting table; the bee nest and the beehive)
          "block.enchantment_table.use", "block.beehive.shear", "block.beehive.exit", "block.beehive.work",
          # (a zombified piglin - server/mobs/mob_zombified_piglin.cpp)
          "entity.zombified_piglin.angry", "entity.zombified_piglin.ambient",
          # (a snow golem - server/mobs/mob_snow_golem.cpp)
          "entity.snow_golem.shoot", "entity.snow_golem.shear", "entity.snow_golem.ambient",
          # (a polar bear - server/mobs/mob_polar_bear.cpp)
          "entity.polar_bear.warning", "entity.polar_bear.ambient", "entity.polar_bear.ambient_baby",
          # (an iron golem - server/mobs/mob_iron_golem.cpp)
          "entity.iron_golem.attack", "entity.iron_golem.damage", "entity.iron_golem.repair",
          # (the saddle a dispenser puts on a pig and on a camel - server/mobs/pickup.cpp)
          "entity.pig.saddle", "entity.camel.saddle", "entity.camel_husk.saddle",
          # (a strider - server/mobs/mob_strider.cpp -, its saddle, and what is ridden: server/mobs/mounts.cpp)
          "entity.strider.happy", "entity.strider.retreat", "entity.strider.eat", "entity.strider.saddle",
          "entity.strider.ambient", "entity.camel.dash", "entity.camel.dash_ready", "entity.camel_husk.dash",
          "entity.camel_husk.dash_ready", "entity.camel_husk.eat", "entity.camel_husk.stand", "entity.camel_husk.sit",
          # (a zombie on a turtle's eggs - server/mobs/goals_blocks.cpp)
          "entity.zombie.destroy_egg",
          # a camel, and how whatever is a horse lands
          "entity.camel.ambient", "entity.camel.eat", "entity.camel.sit", "entity.camel.stand", "entity.horse.land",
          "entity.baby_horse.land",
          # (a horse - server/mobs/mob_horse.cpp -, young and grown, and what is put on one)
          "entity.horse.ambient", "entity.horse.angry", "entity.horse.armor", "entity.horse.breathe", "entity.horse.death",
          "entity.horse.eat", "entity.horse.gallop", "entity.horse.hurt", "entity.horse.jump", "entity.horse.saddle",
          "entity.baby_horse.ambient", "entity.baby_horse.angry", "entity.baby_horse.breathe", "entity.baby_horse.death",
          "entity.baby_horse.eat", "entity.baby_horse.hurt",
          # (...and its kin, that and mob_llama.cpp)
          "entity.donkey.angry", "entity.donkey.chest", "entity.donkey.eat", "entity.donkey.jump",
          "entity.mule.angry", "entity.mule.chest", "entity.mule.eat", "entity.mule.jump",
          "entity.skeleton_horse.ambient_water", "entity.skeleton_horse.gallop_water", "entity.skeleton_horse.jump_water",
          "entity.skeleton_horse.step_water", "entity.zombie_horse.angry", "entity.zombie_horse.eat",
          "entity.llama.angry", "entity.llama.chest", "entity.llama.eat", "entity.llama.spit", "entity.llama.swag",
          # (...what each says for itself: the tests' to know)
          "entity.donkey.ambient", "entity.mule.ambient", "entity.skeleton_horse.ambient", "entity.zombie_horse.ambient",
          "entity.llama.ambient",
          # (a hoglin - server/mobs/mob_hoglins.cpp)
          "entity.hoglin.ambient", "entity.hoglin.angry", "entity.hoglin.attack", "entity.hoglin.retreat",
          "entity.hoglin.converted_to_zombified",
          # (a sniffer - server/mobs/mob_sniffer.cpp - and the egg it leaves)
          "entity.sniffer.eat", "entity.sniffer.idle", "entity.sniffer.scenting", "entity.sniffer.sniffing", "entity.sniffer.happy",
          "entity.sniffer.digging_stop", "entity.sniffer.drop_seed", "block.sniffer_egg.plop",
          # (a long jump of a goat's - server/mobs/behaviors_jump.cpp)
          "entity.goat.long_jump", "entity.goat.step",
          # (a goat - server/mobs/mob_goat.cpp -, and what one that screams sounds like)
          "entity.goat.ambient", "entity.goat.eat", "entity.goat.milk", "entity.goat.prepare_ram", "entity.goat.ram_impact",
          "entity.goat.horn_break", "entity.goat.screaming.ambient", "entity.goat.screaming.eat", "entity.goat.screaming.milk",
          "entity.goat.screaming.prepare_ram", "entity.goat.screaming.ram_impact", "entity.goat.screaming.long_jump",
          "entity.goat.screaming.hurt", "entity.goat.screaming.death",
          # (a frog - server/mobs/mob_frog.cpp, behaviors_water.cpp, behaviors_jump.cpp - and what the tests hear of it)
          "entity.frog.ambient", "entity.frog.eat", "entity.frog.lay_spawn", "entity.frog.long_jump", "entity.frog.step",
          "entity.frog.tongue",
          # (a player that goes into water, to the others; its steps and strokes are gen_steps')
          "entity.player.splash", "entity.player.splash.high_speed",
          "entity.boat.paddle_water", "entity.boat.paddle_land",    # (server/entities/boats.cpp)
          # (a creaking - server/mobs/mob_creaking.cpp - and its heart, server/blocks/creaking_hearts.cpp)
          "entity.creaking.ambient", "entity.creaking.activate", "entity.creaking.deactivate", "entity.creaking.attack",
          "entity.creaking.death", "entity.creaking.freeze", "entity.creaking.unfreeze", "entity.creaking.spawn",
          "entity.creaking.sway", "entity.creaking.twitch", "block.creaking_heart.hurt", "block.creaking_heart.spawn",
          "block.resin.place",
          # (soul speed - server/entities/boots.cpp plays it by its table's number, the tests by this name)
          "particle.soul_escape",
          # (shears on what grows)
          "block.growing_plant.crop",
          # (who comes out of a bucket and goes into one - server/items/mob_buckets.cpp; what a bucket sounds like as it is emptied
          # of somebody is its row's, gen::mob_bucket: the tests name those)
          "item.bucket.empty_fish", "item.bucket.empty_axolotl", "item.bucket.empty_tadpole", "item.bucket.empty_sulfur_cube",
          "item.bucket.fill_fish", "item.bucket.fill_axolotl", "item.bucket.fill_tadpole", "item.bucket.fill_sulfur_cube",
          "entity.cod.ambient", "entity.salmon.ambient", "entity.tropical_fish.ambient", "entity.axolotl.idle_air",
          # (what a sulfur cube swallows and gives back, the flower of a copper golem - server/mobs/shearing.cpp)
          "entity.sulfur_cube.absorb", "entity.sulfur_cube.eject", "entity.small_sulfur_cube.eat", "entity.copper_golem.shear"]
# (who sells - server/mobs/merchants.cpp -, and the wandering trader)
SOUNDS += ["entity.villager.yes", "entity.villager.no", "entity.villager.trade", "entity.villager.celebrate",
           "entity.wandering_trader.yes", "entity.wandering_trader.no", "entity.wandering_trader.trade",
           "entity.wandering_trader.ambient", "entity.wandering_trader.disappeared", "entity.wandering_trader.reappeared",
           "entity.wandering_trader.drink_milk", "entity.wandering_trader.drink_potion"]
SOUNDS += [f"entity.{frame}.{does}" for frame in ("item_frame", "glow_item_frame")
           for does in ("add_item", "break", "place", "remove_item", "rotate_item")] + ["entity.armor_stand.place", "entity.painting.break", "entity.painting.place", "entity.cushion.break", "entity.cushion.place", "entity.cushion.sit", "entity.cushion.get_up"]
PARTICLES = ["dust_plume", "explosion", "explosion_emitter", "poof", "smoke", "sweep_attack", "damage_indicator", "crit", "gust_emitter_small",
             "gust_emitter_large", "sculk_soul", "vibration", "note", "happy_villager", "pause_mob_growth", "reset_mob_growth",
             "item", "block", "splash", "bubble", "fishing", "dragon_breath",
             "trail", "block_crumble", "soul"]


def load_gamedata(d) -> dict:
    """gamedata/blocks.json and items.json by name, states.json as it is (written by `mcgen.py gamedata`)."""
    out = {}
    for section in ("blocks", "items"):
        path = d / "gamedata" / f"{section}.json"
        if not path.exists():
            die(f"gamedata/{section}.json is missing (block classes, loot tables, crafting remainders).\n"
                "       Run `mcgen.py gamedata` - it executes the jar like `reports` does, ask the user first.")
        out[section] = {e["name"]: e for e in json.loads(path.read_text())[section]}
    path = d / "gamedata" / "states.json"
    if not path.exists():
        die("gamedata/states.json is missing - run: mcgen.py gamedata")
    out["states"] = json.loads(path.read_text())  # per-state columns, indexed by state id
    path = d / "gamedata" / "entities.json"
    if not path.exists():
        die("gamedata/entities.json is missing - run: mcgen.py gamedata")
    out["entities"] = json.loads(path.read_text())  # entity types: class chains, default attributes
    path = d / "gamedata" / "enums.json"
    if not path.exists():
        die("gamedata/enums.json is missing - run: mcgen.py gamedata")
    out["enums"] = json.loads(path.read_text())["enums"]  # enum constants in ordinal order
    path = d / "gamedata" / "fluids.json"
    if not path.exists():
        die("gamedata/fluids.json is missing - run: mcgen.py gamedata")
    out["fluids"] = json.loads(path.read_text())  # fluid states: which fluid, how much of it
    path = d / "gamedata" / "statics.json"
    if not path.exists():
        die("gamedata/statics.json is missing - run: mcgen.py gamedata")
    out["statics"] = json.loads(path.read_text())["classes"]  # static tables of classes (WeatheringCopper.NEXT_BY_BLOCK)
    return out


def ported_block(game_block: dict):
    """(kind, placement, item classes) of a block whose own class is ported, else None. Checks the hook set."""
    cls = game_block["class"][0]
    if cls not in PORTED_BLOCKS:
        return None
    kind, place, hooks, *item = PORTED_BLOCKS[cls]
    if set(game_block["hooks"]) != hooks:
        die(f"{game_block['name']}: {cls} overrides {sorted(set(game_block['hooks']) ^ hooks)} differently from the version "
            "the server's port was written against - read the class again, then update PORTED_BLOCKS")
    classes = item[0] if item else "BlockItem"
    return kind, place, (classes,) if isinstance(classes, str) else classes


# Item classes whose use the server implements, as PORTED_BLOCKS is for blocks: the class -> its
# ItemInfo::kind and every hook of Item it overrides. A hook another version adds stops the
# generator until somebody has read it. (BlockItem and its kin place blocks: ItemInfo::block.)
ITEM_KINDS = ["kPlain", "kSpawnEgg", "kBucket", "kHoneycomb", "kMace", "kBoneMeal", "kMap", "kSolidBucket", "kPlaceOnWater",
              "kScaffolding", "kFlintAndSteel", "kFireCharge", "kSnowball", "kEgg", "kEnderPearl", "kBow", "kArrow", "kBrush",
              "kEmptyMap", "kEnderEye", "kEndCrystal", "kBottle", "kPotion", "kSplashPotion", "kLingeringPotion", "kExperienceBottle",
              "kCrossbow", "kFireworkRocket", "kBundle", "kBook", "kInstrument", "kCompass", "kDebugStick", "kSpyglass",
              "kTrident", "kWindCharge", "kFishingRod", "kMobBucket",
              "kItemFrame", "kPainting", "kArmorStand", "kCushion", "kBoat", "kMinecart", "kFoodOnAStick", "kShears", "kLead",
              "kKnowledgeBook", "kIceBall"]
PORTED_ITEMS = {
    # A hit that comes down on its victim (server/entities/combat.cpp): getItemDamageSource - mace_smash where it can
    # smash - getAttackDamageBonus - by how far its holder fell - hurtEnemy - the holder stops falling, the
    # ground shakes, what stands about is thrown - postHurtEnemy - and has not fallen.
    "MaceItem": ("kMace", {"getAttackDamageBonus", "getItemDamageSource", "hurtEnemy", "postHurtEnemy"}),
    # use: the bucket emptied where its holder looks, or filled (server/items/buckets.cpp). What it
    # holds is BucketItem.content - the fluid whose bucket it is (fluid::kBucket).
    "BucketItem": ("kBucket", {"use"}),
    # useOn: BlockItem's - its block is placed, with the bucket's own sound (a field: gen.py holds it to the one the
    # server plays) - and the bucket is empty then (server/blocks/block_actions.cpp). The other three are BlockItem's:
    # what a container item may hold, what an item entity leaves when it is destroyed, the client's tooltip.
    "SolidBucketItem": ("kSolidBucket", {"canFitInsideContainerItems", "onDestroyed", "shouldPrintOpWarning", "useOn"}),
    # useOn: the egg on a block (server/items/spawn_eggs.cpp). use: in the liquid its holder looks at, by
    # world::clip (spawn_eggs.cpp, SpawnEggItem.use). shouldPrintOpWarning: the client's tooltip.
    "SpawnEggItem": ("kSpawnEgg", {"useOn", "use", "shouldPrintOpWarning"}),
    # useOn: copper waxed (server/items/transformers.cpp; the table is HoneycombItem.WAXABLES). What it
    # does to a sign is the sign's (SignApplicator: server/blocks/signs.cpp).
    "HoneycombItem": ("kHoneycomb", {"useOn"}),
    # useOn: growCrop - what the block it is used on makes of it (BONEMEAL below; server/blocks/crops.cpp) - and
    # growWaterPlant: seagrass, and corals where the biome has them, on the ground under water (server/blocks/water_plants.cpp).
    "BoneMealItem": ("kBoneMeal", {"useOn"}),
    # inventoryTick: whoever carries a map is on it, is told what it shows, and - with it in a hand - draws
    # what is around (server/items/maps.cpp). onCraftedPostProcess: a map made larger or locked at a cartography
    # table (Game::map_crafted). useOn: a banner's mark (Game::use_map).
    "MapItem": ("kMap", {"inventoryTick", "onCraftedPostProcess", "useOn"}),
    # use: a map of where its holder stands (Game::use_empty_map).
    "EmptyMapItem": ("kEmptyMap", {"use"}),
    # interactLivingEntity: what the item does to something that lives, asked by the entity's handler for the item in
    # the hand (server/mobs/interact.cpp, Game::interact_on) - a name tag names it (name_with_tag). No kind of its own: nothing else
    # asks. (A dye has no hook: what it does to a sheep is the sheep's, to a sign the sign's, SignApplicator.)
    "NameTagItem": ("kPlain", {"interactLivingEntity"}),
    # useOn: whom its holder leads is tied to the fence (server/entities/leashes.cpp: Game::bind_led) - as a click on the fence
    # without it does (FenceBlock.useWithoutItem). That it puts a mob on a lead is the entity's (Entity.interact).
    "LeadItem": ("kLead", {"useOn"}),
    # use: its block is placed on the water its holder looks at - a source, nothing wet above (the lily pad,
    # frogspawn). useOn: nothing ("PASS"): it is not placed against a block.
    "PlaceOnFluidBlockItem": ("kPlaceOnWater", {"canFitInsideContainerItems", "onDestroyed", "shouldPrintOpWarning", "use",
                                                "useOn"}),
    # updatePlacementContext: used on scaffolding, the piece goes to the end of the row, the way its holder looks
    # (or up); mustSurvive is false - one that nothing holds is placed, and falls (server/blocks/attached.cpp).
    "ScaffoldingBlockItem": ("kScaffolding", {"canFitInsideContainerItems", "onDestroyed", "shouldPrintOpWarning", "useOn"}),
    # useOn: a candle, or a cake's, is lit (server/blocks/candles.cpp). The fire they put where nothing is lit - and the
    # campfire - wait for fire: FireBlock goes out in the rain, and there is no weather.
    "FlintAndSteelItem": ("kFlintAndSteel", {"useOn"}),
    "FireChargeItem": ("kFireCharge", {"useOn"}),
    # useOn: an eye into an end portal frame, and the portal where twelve make a ring (server/blocks/portal_blocks.cpp). use:
    # thrown, it flies towards the nearest stronghold (EyeOfEnder: server/entities/ender_eyes.cpp); its getUseDuration is
    # "return 0", and who threw one holds its hand up until the button is let go of.
    "EnderEyeItem": ("kEnderEye", {"getUseDuration", "use", "useOn"}),
    # useOn: put down on obsidian or bedrock, where nobody is in the way - and the dragon is called back where four stand
    # about the way home (server/end/crystals.cpp).
    "EndCrystalItem": ("kEndCrystal", {"useOn"}),
    # use: thrown the way its holder looks (server/entities/projectiles.cpp: Game::throw_item) - a snowball, an egg of any
    # colour, a pearl, a ball of ice. Each is a ProjectileItem too but the pearl (asProjectile: what a dispenser makes of it).
    "SnowballItem": ("kSnowball", {"use"}),
    "IceBallItem": ("kIceBall", {"use"}),
    "EggItem": ("kEgg", {"use"}),
    "EnderpearlItem": ("kEnderPearl", {"use"}),
    # use: drawn, for as long as the button is down (getUseDuration: an hour of ticks) - releaseUsing: and shot, as
    # hard as it was drawn (server/entities/projectiles.cpp: Game::release_bow). getUseAnimation: its client's.
    "BowItem": ("kBow", {"getUseAnimation", "getUseDuration", "releaseUsing", "use"}),
    # use: shot, if it is loaded; else drawn (getUseDuration: an hour) - onUseTick: heard as it is, and loaded when it is drawn
    # in full. releaseUsing does nothing, and useOnRelease has it one tick more as the button comes up
    # (server/items/ranged_weapons.cpp). getUseAnimation: its client's.
    "CrossbowItem": ("kCrossbow", {"getUseAnimation", "getUseDuration", "onUseTick", "releaseUsing", "use", "useOnRelease"}),
    # useOn: set off where it was clicked. use: who glides holds on to it. (server/entities/fireworks.cpp; a dispenser's and a
    # crossbow's come of asProjectile and CrossbowItem.createProjectile.)
    "FireworkRocketItem": ("kFireworkRocket", {"use", "useOn"}),
    # useOn: held to a block, for ten seconds at the most (getUseDuration) - onUseTick: every tenth tick of that the
    # block it is held to is brushed: heard, and a BrushableBlock gives a little more (server/blocks/brushing.cpp).
    # getUseAnimation: its client's.
    "BrushItem": ("kBrush", {"getUseAnimation", "getUseDuration", "onUseTick", "useOn"}),
    # What a bow shoots and a dispenser shoots (ArrowItem.createArrow, asProjectile: no hook of Item's). The one
    # with a potion: getDefaultInstance and getName are of the stack as it is shown.
    "ArrowItem": ("kArrow", set()),
    "SpectralArrowItem": ("kArrow", set()),
    "TippedArrowItem": ("kArrow", {"getDefaultInstance", "getName"}),
    # use: the breath of a dragon about, or water from a source its holder looks at, into it (server/items/bottles.cpp:
    # Game::use_bottle). What it takes out of a cauldron and a hive is the block's.
    "BottleItem": ("kBottle", {"use"}),
    # useOn: a bottle of water makes mud of what is in #convertible_to_mud (server/items/bottles.cpp: Game::use_potion_on) -
    # those that are thrown too: the two classes below are PotionItems. (Drunk it is by its components.) getDefaultInstance
    # and getName are of the stack as it is shown.
    "PotionItem": ("kPotion", {"getDefaultInstance", "getName", "useOn"}),
    # use: thrown twenty degrees over where its holder looks (server/entities/projectiles.cpp: Game::throw_item); what it does where it
    # breaks is server/entities/potions.cpp's.
    "SplashPotionItem": ("kSplashPotion", {"getDefaultInstance", "getName", "use", "useOn"}),
    "LingeringPotionItem": ("kLingeringPotion", {"getDefaultInstance", "getName", "use", "useOn"}),
    "ExperienceBottleItem": ("kExperienceBottle", {"use"}),
    # overrideStackedOnOther, overrideOtherStackedOnMe: a click with a bundle, or on one, in any menu (server/items/bundles.cpp:
    # Menu::bundle_click; what goes into one is item/bundle.cpp's). use, getUseDuration, onUseTick: held up, it is emptied
    # (Game::bundle_tick). onDestroyed: what it held lies where it burnt (Game::spill_destroyed). The other five are its
    # client's: the bar under it, its picture in a tooltip, how the arm holds it.
    "BundleItem": ("kBundle", {"getBarColor", "getBarWidth", "getTooltipImage", "getUseAnimation", "getUseDuration", "isBarVisible",
                               "onDestroyed", "onUseTick", "overrideOtherStackedOnMe", "overrideStackedOnOther", "use"}),
    # use: openItemGui - a written book opens, resolved; a book and quill its client opens by itself, and says what is
    # in it when that is closed (edit_book: Game::on_edit_book, server/items/books.cpp).
    "WritableBookItem": ("kBook", {"use"}),
    "WrittenBookItem": ("kBook", {"use"}),
    # use: held up for as long as it sounds (getUseDuration), heard as far as its instrument is, and on its cooldown
    # (server/items/held_up.cpp). getUseAnimation: how its client holds it.
    "InstrumentItem": ("kInstrument", {"getUseAnimation", "getUseDuration", "use"}),
    # useOn: bound to the lodestone it is used on; inventoryTick: a lodestone that is gone is pointed at no more
    # (server/items/compasses.cpp). getName: item::computed_name_key; isFoil: its client's.
    "CompassItem": ("kCompass", {"getName", "inventoryTick", "isFoil", "useOn"}),
    # useOn: a head of kelp or of a vine that grows on grows no more (Game::use_shears, server/blocks/growers.cpp). mineBlock: when
    # they wear (gen_mining.ITEM_HOOKS).
    "ShearsItem": ("kShears", {"mineBlock", "useOn"}),
    # canDestroyBlock (the left button: the block stays), useOn: handleInteraction (server/items/debug_stick.cpp).
    "DebugStickItem": ("kDebugStick", {"canDestroyBlock", "useOn"}),
    # use, releaseUsing, finishUsingItem: heard, and held up for a minute at the most (server/items/held_up.cpp).
    "SpyglassItem": ("kSpyglass", {"finishUsingItem", "getUseAnimation", "getUseDuration", "releaseUsing", "use"}),
    # use: held up; releaseUsing: thrown, or - in water and rain, of one with riptide - who holds it flies (server/entities/tridents.cpp).
    "TridentItem": ("kTrident", {"getUseAnimation", "getUseDuration", "releaseUsing", "use"}),
    # use: thrown (server/entities/wind_charges.cpp); a dispenser's is a row of DISPENSER_SHOTS.
    "WindChargeItem": ("kWindCharge", {"use"}),
    # use: the hook is cast, or drawn in (server/entities/fishing.cpp).
    "FishingRodItem": ("kFishingRod", {"use"}),
    # use: BucketItem's - the water poured out where its holder looks - and then who was in it is there (checkExtraContent:
    # server/items/mob_buckets.cpp). Who that is, what it holds besides and how it sounds are its fields: gen::mob_bucket.
    "MobBucketItem": ("kMobBucket", {"use"}),
    # useOn: a frame, or a painting, against the face that is clicked (server/entities/hanging.cpp: Game::hang_item).
    # appendHoverText: the client's tooltip.
    "ItemFrameItem": ("kItemFrame", {"appendHoverText", "useOn"}),
    "HangingEntityItem": ("kPainting", {"appendHoverText", "useOn"}),
    "ArmorStandItem": ("kArmorStand", {"useOn"}),
    "CushionItem": ("kCushion", {"useOn"}),
    # use: a boat, or a raft, in the water its holder looks at, or on the ground (server/entities/boats.cpp). A dispenser's:
    # Game::dispense_boat.
    "BoatItem": ("kBoat", {"use"}),
    # useOn: a cart on a rail (server/entities/minecarts.cpp). A dispenser's: Game::dispense_minecart.
    "MinecartItem": ("kMinecart", {"useOn"}),
    # use: what its holder rides and steers with it runs (server/mobs/mounts.cpp).
    "FoodOnAStickItem": ("kFoodOnAStick", {"use"}),
    # use: the recipes its component names are learnt (server/records/recipe_book.cpp: Game::use_knowledge_book).
    "KnowledgeBookItem": ("kKnowledgeBook", {"use"}),
}
# ...and those that are not ported yet: they do nothing.
UNPORTED_ITEMS: set[str] = set()
assert {kind for kind, _ in PORTED_ITEMS.values()} <= set(ITEM_KINDS), "a kind of PORTED_ITEMS is not in ITEM_KINDS"
# What a dispenser does with an item is the item's component `minecraft:dispense_behavior`: the name of a file of data/minecraft/dispense_behavior, a list of
# steps of which each is tried until one has done something. These are the lists server/redstone/dispensers.cpp and dispense_items.cpp are written to, by the
# types of their steps; gen.py stops at another.
DISPENSE_BEHAVIORS = {
    "armor_stand": "place_armor_stand", "boat": "place_boat drop_item", "bone_meal": "grow_plant", "brush": "brush_armadillo",
    "carved_pumpkin": "spawn_golem_from_carved_pumpkin equip_sulfur_cube equip", "chest": "equip_chest drop_item", "default": "equip_sulfur_cube drop_item",
    "default_projectile": "shoot_projectile", "dropper": "insert_into_container drop_item", "empty_bucket": "fill_bucket drop_item",
    "equipment": "equip drop_item", "filled_bucket": "empty_bucket drop_item", "fire_charge": "shoot_projectile", "firework_rocket": "shoot_projectile",
    "flint_and_steel": "ignite", "glass_bottle": "fill_bottle drop_item", "glowstone": "charge_respawn_anchor equip_sulfur_cube drop_item",
    "honeycomb": "transform_block drop_item", "minecart": "place_minecart drop_item", "potion": "convert_to_mud drop_item", "shears": "shear",
    "shulker_box": "place_block", "spawn_egg": "spawn_mob", "thrown_potion": "shoot_projectile", "tnt": "equip_sulfur_cube spawn_tnt",
    "wind_charge": "shoot_projectile", "wither_skeleton_skull": "spawn_wither_from_wither_skeleton_skull equip"}
# ...of which these are what an item has that asks for nothing of its own: it is swallowed by a sulfur cube, worn, hatched, or dropped.
DISPENSE_DEFAULTS = {"default", "equipment", "spawn_egg"}
# The kinds of item a dispenser shoots, and as what (gen::dispenser::kShoot*) - all there are. (The pearl is no ProjectileItem: a dispenser drops it.)
DISPENSER_SHOTS = {"kArrow": "kShootArrow", "kSnowball": "kShootSnowball", "kEgg": "kShootEgg", "kSplashPotion": "kShootSplashPotion",
                   "kLingeringPotion": "kShootLingeringPotion", "kExperienceBottle": "kShootExperienceBottle",
                   "kFireworkRocket": "kShootRocket", "kWindCharge": "kShootWindCharge", "kFireCharge": "kShootFireCharge"}
# ...and where each leaves - so far along the face from the middle, and so far up - and what is heard, None: a launch (level event 1002). Of all others the
# first row. server/redstone/dispensers.cpp has the same.
DISPENSER_LEAVES = {None: (0.7, 0.1, None), "kFireworkRocket": (0.50001, 0.0, "minecraft:entity.firework_rocket.shoot"),
                    "kWindCharge": (1.0, 0.0, "minecraft:entity.wind_charge.throw"), "kFireCharge": (1.0, 0.0, "minecraft:entity.blaze.shoot")}
# BonemealableBlock, by class: the classes whose three methods are ported (Game::use_bone_meal has a case
# for the kind of each), and the ones that are placeable and take no bone meal here, with what they
# would take. gen.py stops at a placeable block that is a BonemealableBlock and in neither.
BONEMEAL = {"CropBlock", "CarrotBlock", "PotatoBlock", "BeetrootBlock", "TorchflowerCropBlock", "StemBlock", "PitcherCropBlock",
            "KelpBlock", "KelpPlantBlock", "TwistingVinesBlock", "TwistingVinesPlantBlock", "WeepingVinesBlock",
            "WeepingVinesPlantBlock", "CaveVinesBlock", "CaveVinesPlantBlock", "SweetBerryBushBlock", "CocoaBlock",
            "BambooSaplingBlock", "BambooStalkBlock", "SaplingBlock", "MangrovePropaguleBlock", "MangroveLeavesBlock"}
# ...and the classes Game::use_bone_meal has no kind of its own for: what the class does with bone meal
# (proto::gen::meal::k*, server/blocks/bone_meal.cpp), by class - the first of a block's classes that is here.
MEALS = {
    "GrassBlock": "kGrass",                        # short grass and the biome's flowers around it: placed features
    "NyliumBlock": "kNylium",                      # the nether's vegetation around it: a feature
    "BonemealableFeaturePlacerBlock": "kPlacer",   # moss: its feature on it (a field of the block)
    "AzaleaBlock": "kAzalea",                      # TreeGrower.AZALEA
    "MushroomBlock": "kMushroom",                  # the huge one: its feature (a field)
    "NetherFungusBlock": "kFungus",                # the huge one, on its own nylium (fields)
    "NetherrackBlock": "kNetherrack",              # the nylium beside it
    "RootedDirtBlock": "kRootedDirt",              # hanging roots under it
    "TallGrassBlock": "kTallGrass",                # the plant of two blocks it grows into
    "ShortDryGrassBlock": "kShortDryGrass",        # tall dry grass
    "TallDryGrassBlock": "kTallDryGrass",          # short dry grass beside it
    "BushBlock": "kBush",                          # another beside it
    "FireflyBushBlock": "kBush",
    "FlowerBedBlock": "kFlowerBed",                # one more in the block, or one dropped
    "TallFlowerBlock": "kTallFlower",              # one of itself dropped
    "SeagrassBlock": "kSeagrass",                  # the tall one, under water
    "SeaPickleBlock": "kSeaPickle",                # four of it, and more around on coral blocks
    "HangingMossBlock": "kHangingMoss",            # one more of it under its tip
    "MossyCarpetBlock": "kMossyCarpet",            # the carpet that hangs above its base, with every side it can have
    "GlowLichenBlock": "kLichen",                  # one more face of it, in the block or around the corner (MultifaceSpreader)
    "ShelfMushroomBlock": "kShelfMushroom",        # the larger one
    "SmallDripleafBlock": "kSmallDripleaf",        # a big one in its place, two to five blocks high
    "BigDripleafBlock": "kBigDripleaf",            # a stem, and the leaf one higher
    "BigDripleafStemBlock": "kBigDripleafStem",    # the same, of the leaf at its top
}
BONEMEAL |= set(MEALS)
UNPORTED_BONEMEAL = {}

# Item.useOn of an item with a BLOCK_TRANSFORMER component (26.x: an axe is no class any more, it
# is this component naming data/minecraft/block_transformer/axe.json): the transformers whose
# every transform the server has a word for (block_transforms below, server/items/transformers.cpp).
PORTED_TRANSFORMERS = {"minecraft:axe", "minecraft:hoe", "minecraft:honeycomb", "minecraft:shovel"}
# ...and the ones it leaves alone, with what they would take.
UNPORTED_TRANSFORMERS: dict = {}
# BuiltInLootTables that a click on a block runs (Block.dropFromBlockInteractLootTable), by the name the
# server has for each (gen::loot::k*; a transform names its own by its place here, from 1): shears on a
# pumpkin, a hoe on rooted dirt.
INTERACT_TABLES = {"kCarvePumpkin": "minecraft:carve/pumpkin", "kTillRootedDirt": "minecraft:till/rooted_dirt",
                   "kHarvestCaveVine": "minecraft:harvest/cave_vine", "kHarvestSweetBerryBush": "minecraft:harvest/sweet_berry_bush",
                   "kHarvestBeehive": "minecraft:harvest/beehive"}
# ...and of those the ones that ask about the block that was clicked (match_block): the block it is, always.
INTERACT_BLOCKS = {"minecraft:harvest/sweet_berry_bush": "minecraft:sweet_berry_bush"}


def block_transforms(vanilla, game: dict, block_ids: dict, first: dict, in_world, sound, item_names: list,
                     components_of, tagged) -> str:
    """The tables of BlockTransformer.transformBlock and of HoneycombItem.WAXABLES.

    A transform of a ported transformer is a RuleBasedStateProvider whose every rule is "this
    block" -> CopyPropertiesProvider of another block: BlockState.withPropertiesOf, which for
    two blocks of the same properties is the same offset from the block's first state - or (the
    hoe's) "a block of this tag, with air on it" -> a state: a rule a block of the tag here. A rule
    whose result the server cannot simulate (`in_world`) is kept with nothing to become: the
    click does nothing there. Anything else stops the generator."""
    names = sorted(n[len("data/minecraft/block_transformer/"):-len(".json")] for n in vanilla.names
                   if n.startswith("data/minecraft/block_transformer/") and n.endswith(".json"))
    particles = {c["serialized"]: c["levelEvent"]
                 for c in game["enums"]["net.minecraft.core.component.BlockTransformer$TransformParticle"]}
    types = {c["serialized"] for c in game["enums"]["net.minecraft.core.component.BlockTransformer$TransformType"]}
    if types != {"single_block", "copper_chest"}:
        die(f"BlockTransformer.TransformType is {sorted(types)}: server/items/transformers.cpp knows single_block and copper_chest")
    faces = ["down", "up", "north", "south", "west", "east"]  # Direction, by ordinal

    def same_properties(a: str, b: str, what: str) -> int:
        """`b`'s first state if the server can have it in the world, else 0."""
        if a not in block_ids or b not in block_ids:
            die(f"{what}: {a} -> {b} names a block that is none")
        if game["blocks"][a]["properties"] != game["blocks"][b]["properties"]:
            die(f"{what}: {a} and {b} have other properties - withPropertiesOf is no offset then")
        return first[b] if in_world(a) and in_world(b) else 0

    transformer_first, transforms, rules = [0], [], []
    for short in names:
        name = "minecraft:" + short
        if name in UNPORTED_TRANSFORMERS:
            transformer_first.append(len(transforms))
            continue
        if name not in PORTED_TRANSFORMERS:
            die(f"block transformer {name} is new: port it (PORTED_TRANSFORMERS) or say what it would take "
                "(UNPORTED_TRANSFORMERS)")
        for i, tr in enumerate(json.loads(vanilla.zip.read(f"data/minecraft/block_transformer/{short}.json"))):
            where = f"block transformer {name}, transform {i}"
            extra = set(tr) - {"block_state_provider", "item_damage_per_use", "sound", "particle", "transform_type",
                               "update_from_neighbors", "disallowed_faces", "loot", "drop_strategy", "consume_on_use"}
            if extra:
                die(f"{where}: {sorted(extra)} - server/items/transformers.cpp has no word for that")
            provider = tr["block_state_provider"]
            if provider.get("type") != "minecraft:rule_based" or set(provider) != {"type", "rules"}:
                die(f"{where}: its provider is not rules alone")
            if not isinstance(tr["sound"], str):
                die(f"{where}: a sound that is no registered event")
            start = len(rules)
            for rule in provider["rules"]:
                test, then = rule["if_true"], rule["then"]
                if set(rule) != {"if_true", "then"}:
                    die(f"{where}: a rule of more than a test and a result: {rule}")
                # The test: which block it is - one, or one of a tag - and (all_of) air on it.
                air_above = False
                if test.get("type") == "minecraft:all_of":
                    above = test.get("predicates", [None, None])[1:]
                    if (set(test) != {"type", "predicates"} or len(test["predicates"]) != 2 or above != [
                            {"type": "minecraft:matching_block_tag", "offset": [0, 1, 0], "tag": "minecraft:air"}]):
                        die(f"{where}: an all_of that is not 'this, and air on it': {test}")
                    test, air_above = test["predicates"][0], True
                if test.get("type") == "minecraft:matching_blocks" and set(test) == {"type", "blocks"} and isinstance(test["blocks"], str):
                    sources = [test["blocks"]]
                elif test.get("type") == "minecraft:matching_block_tag" and set(test) == {"type", "tag"}:
                    sources = tagged(test["tag"])
                else:
                    die(f"{where}: a test server/items/transformers.cpp has no word for: {test}")
                for source in sources:
                    if then.get("type") == "minecraft:copy_properties" and set(then) == {"type", "source"} and isinstance(
                            then["source"], dict) and set(then["source"]) <= {"id", "properties"}:
                        into, exact = then["source"]["id"], 0
                        state = same_properties(source, into, where)
                    elif "type" not in then and "id" in then and set(then) <= {"id", "properties"}:
                        # A state as it is written: every property of the block named, or none where it has none.
                        into, exact, props = then["id"], 1, game["blocks"][then["id"]]["properties"]
                        if {p["name"] for p in props} != set(then.get("properties", {})):
                            die(f"{where}: {then} does not say every property of its block")
                        state = first[into] + sum(p["values"].index(then["properties"][p["name"]]) * p["stride"] for p in props)
                        state = state if in_world(source) and in_world(into) else 0
                    else:
                        die(f"{where}: a result that is neither a block with the properties of the old one nor a state: {then}")
                    rules.append((block_ids[source], state, exact | (2 if air_above else 0),
                                  f"{source.split(':', 1)[1]} -> {into.split(':', 1)[1]}"))
            flags = (1 if tr.get("update_from_neighbors", True) else 0) | (2 if tr.get("transform_type") == "copper_chest" else 0)
            # What the click gives besides (Block.dropFromBlockInteractLootTable), and from where (DropStrategy).
            strategy = tr.get("drop_strategy", "from_middle")
            if strategy not in ("from_middle", "clicked_face") or ("loot" not in tr and "drop_strategy" in tr):
                die(f"{where}: drop_strategy {strategy}")
            flags |= (4 if strategy == "clicked_face" else 0) | (0 if tr.get("consume_on_use", True) else 8)
            if "loot" in tr and tr["loot"] not in INTERACT_TABLES.values():
                die(f"{where}: its loot table {tr['loot']} is not one of gen_game.INTERACT_TABLES")
            loot = 1 + list(INTERACT_TABLES.values()).index(tr["loot"]) if "loot" in tr else 0
            if tr.get("transform_type", "single_block") not in types or tr.get("particle", "none") not in particles:
                die(f"{where}: a transform type or a particle that is none")
            damage = tr.get("item_damage_per_use", 0)
            if not isinstance(damage, int) or not 0 <= damage <= 255:
                die(f"{where}: item_damage_per_use {damage}")
            transforms.append((start, len(rules) - start, sound(tr["sound"]), particles[tr.get("particle", "none")],
                               sum(1 << faces.index(f) for f in tr.get("disallowed_faces", [])), flags, tr["sound"], damage, loot))
        transformer_first.append(len(transforms))
    if any(v >= 1 << 16 for tr in transforms for v in tr[:4]) or len(transforms) > 255:
        die("the block transforms do not fit their table")

    t = ["// BlockTransformer.transformBlock (data/minecraft/block_transformer/): what an item with a\n"
         "// BLOCK_TRANSFORMER component does to the block it is used on. A transformer is its transforms\n"
         "// in order, a transform its rules in order.\n"
         "struct BlockTransform {\n"
         "    unsigned short first_rule, rules;  // kTransformRules[first_rule .. first_rule + rules)\n"
         "    unsigned short sound;              // sound_event id\n"
         "    unsigned short level_event;        // TransformParticle.levelEvent, 0 = none\n"
         "    unsigned char disallowed_faces;    // a bit a Direction\n"
         "    unsigned char flags;               // kTransform*, below\n"
         "    unsigned char item_damage;         // itemDamagePerUse: what the stack wears by (hurtAndBreak)\n"
         "    unsigned char loot;                // what the click gives besides: gen::loot::kInteractTables[loot], 0 = nothing\n"
         "};\n"
         "inline constexpr unsigned char kTransformFromNeighbors = 1;  // updateFromNeighbors: Block.updateFromNeighbourShapes first\n"
         "inline constexpr unsigned char kTransformCopperChest = 2;    // TransformType.COPPER_CHEST: the other half is shown too\n"
         "inline constexpr unsigned char kTransformDropAtFace = 4;     // DropStrategy.CLICKED_FACE: its loot comes out of the face clicked\n"
         "inline constexpr unsigned char kTransformKeepsItem = 8;      // consumeOnUse is false: a stackable item is not used up\n"
         "// A rule: this block becomes that one with its properties (CopyPropertiesProvider) - `into` is the\n"
         "// first state of it, the offset stays - or (kRuleExact) the state `into` as it is. 0: a block the server\n"
         "// cannot simulate, nothing is done. kRuleAirAbove: only with air (#air) on the block.\n"
         "struct TransformRule {\n    unsigned short block, into;\n    unsigned char flags;\n};\n"
         "inline constexpr unsigned char kRuleExact = 1, kRuleAirAbove = 2;\n"]
    t.append("// The transformers by name, sorted: kTransforms[kTransformerFirst[i] .. kTransformerFirst[i + 1]).\n"
             f"// {', '.join(names)}; without transforms: not ported (gen_game.py, UNPORTED_TRANSFORMERS).\n"
             f"inline constexpr unsigned char kTransformerFirst[{len(transformer_first)}] = {{"
             f"{', '.join(map(str, transformer_first))}}};\n")
    t.append(f"inline constexpr BlockTransform kTransforms[{max(len(transforms), 1)}] = {{\n")
    for tr in transforms:
        t.append(f"    {{{tr[0]}, {tr[1]}, {tr[2]}, {tr[3]}, 0x{tr[4]:02X}, {tr[5]}, {tr[7]}, {tr[8]}}},  // {tr[6].split(':', 1)[1]}\n")
    t.append(f"}};\ninline constexpr TransformRule kTransformRules[{max(len(rules), 1)}] = {{\n")
    for r in rules:
        t.append(f"    {{{r[0]}, {r[1]}, {r[2]}}},  // {r[3]}\n")
    t.append("};\n")
    # ItemStack.get(BLOCK_TRANSFORMER) of a stack whose patch says nothing of it: the item's own.
    of = []
    for item in item_names:
        own = components_of(item).get("minecraft:block_transformer")
        if own is not None and (not isinstance(own, str) or own[len("minecraft:"):] not in names):
            die(f"{item}: its block_transformer is {own}, not one of {names}")
        of.append(names.index(own[len("minecraft:"):]) + 1 if own else 0)
    t.append("// The item's default BLOCK_TRANSFORMER: its place in kTransformerFirst + 1, 0 = it has none.\n"
             f"inline constexpr unsigned char kTransformerOf[{len(of)}] = {{\n    {', '.join(map(str, of))}\n}};\n")
    # HoneycombItem.WAXABLES: getWaxed(state) is the waxed block withPropertiesOf(state).
    statics = game["statics"]["net.minecraft.world.item.HoneycombItem"]
    waxables = statics["WAXABLES"]
    if {v: k for k, v in waxables.items()} != statics["WAX_OFF_BY_BLOCK"]:
        die("HoneycombItem.WAX_OFF_BY_BLOCK is not WAXABLES the other way round")
    waxed = [0] * len(block_ids)
    for plain, with_wax in waxables.items():
        waxed[block_ids[plain]] = same_properties(plain, with_wax, "HoneycombItem.WAXABLES")
    t.append("// HoneycombItem.WAXABLES by block: the first state of the block it is with wax on (the offset stays),\n"
             "// 0 = it takes none - or is a block the server cannot simulate.\n"
             f"inline constexpr unsigned short kWaxed[{len(waxed)}] = {{\n    {', '.join(map(str, waxed))}\n}};\n\n")
    return "".join(t)


def ported_item(game_item: dict) -> str:
    """ItemInfo::kind of an item: its own class's in PORTED_ITEMS, the hook set checked; else kPlain."""
    cls = game_item["class"][0]
    if cls not in PORTED_ITEMS:
        if "use" in game_item["hooks"] and cls not in UNPORTED_ITEMS:
            die(f"{game_item['name']}: {cls} has a `use` of its own and is not in PORTED_ITEMS: it would be used by its components")
        return "kPlain"
    kind, hooks = PORTED_ITEMS[cls]
    if set(game_item["hooks"]) != hooks:
        die(f"{game_item['name']}: {cls} overrides {sorted(set(game_item['hooks']) ^ hooks)} differently from the version "
            "the server's port was written against - read the class again, then update PORTED_ITEMS")
    return kind


# ----------------------------------------------------------------------------- explosion drops

# ----------------------------------------------------------------------------- fuel

# AbstractFurnaceBlockEntity.getSpeedMultiplier of every fuel in a smoker and a blast furnace
# (context_float_provider/cooking/fast_speed_multiplier): one number for all of them, which
# fuel_ticks holds each fuel to. In a furnace it is 1.
FAST_COOKING_SPEED = 2.0
FAST_COOKERS = ("minecraft:smoker", "minecraft:blast_furnace")


def fuel_ticks(vanilla, comps: dict, name: str) -> tuple[int, int]:
    """AbstractFurnaceBlockEntity.getBurnDuration of the item: its cooking_fuel burn time in a
    furnace, and in a smoker or a blast furnace. (0, 0): not a fuel.

    26.x: the component names two context providers (data/minecraft/context_int_provider,
    context_float_provider) that ask whether the block is #fast_cooking - a smoker or a blast
    furnace. Evaluated here for each of the three blocks; the two fast ones must agree, and the
    speed multiplier must come out as 1 in a furnace and as FAST_COOKING_SPEED in the others.
    """
    fuel = comps.get("minecraft:cooking_fuel")
    if fuel is None:
        return 0, 0

    def read(kind: str, ref):
        path = f"data/minecraft/{kind}/{ref.split(':', 1)[1]}.json"
        if path not in vanilla.names:
            die(f"{name}: cooking_fuel refers to {ref}, which is not in the jar")
        return json.loads(vanilla.zip.read(path))

    def holds(cond, block: str) -> bool:
        p = read("predicate", cond) if isinstance(cond, str) else cond
        if p.get("type") != "minecraft:match_block" or "state" in p:
            die(f"{name}: the fast-cooking condition is no longer a plain match_block: {p}")
        blocks = p["blocks"]
        return block in ([blocks] if isinstance(blocks, str) else blocks)

    def value(kind: str, v, block: str):
        if isinstance(v, (int, float)):
            return v
        if isinstance(v, str):
            return value(kind, read(kind, v), block)
        if v.get("type") == "minecraft:conditional":
            return value(kind, v["on_true"] if holds(v["condition"], block) else v["on_false"], block)
        if v.get("type") == "minecraft:div":
            left, right = value(kind, v["left"], block), value(kind, v["right"], block)
            if right == 0:
                die(f"{name}: burn time divides by zero")
            return int(left / right) if kind == "context_int_provider" else left / right
        die(f"{name}: cooking_fuel provider {v} is not one mcgen evaluates")

    out = []
    for block, want in (("minecraft:furnace", 1.0), *((b, FAST_COOKING_SPEED) for b in FAST_COOKERS)):
        ticks = value("context_int_provider", fuel["burn_time"], block)
        speed = value("context_float_provider", fuel.get("speed_multiplier", 1.0), block)
        if speed != want:
            die(f"{name}: burns with speed multiplier {speed} in a {block} - the server's has {want} for every fuel")
        if ticks != int(ticks) or not 0 < ticks <= 0xFFFF:
            die(f"{name}: burn time {ticks} in a {block} does not fit ItemInfo::fuel_ticks")
        out.append(int(ticks))
    if len(set(out[1:])) != 1:
        die(f"{name}: burns for {out[1:]} in {FAST_COOKERS} - ItemInfo has one burn time for both")
    return out[0], out[1]


# ----------------------------------------------------------------------------- recipes

def _varint(n: int) -> bytes:
    out = bytearray()
    n &= 0xFFFFFFFF
    while True:
        b = n & 0x7F
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def _str(s: str) -> bytes:
    raw = s.encode("utf-8")
    return _varint(len(raw)) + raw


def shrink(pattern: list[str]) -> list[str]:
    """ShapedRecipePattern.shrink: the pattern without its empty border rows and columns."""
    left, right, top, bottom = 1 << 30, 0, 0, 0
    for i, line in enumerate(pattern):
        first = len(line) - len(line.lstrip(" "))
        last = len(line.rstrip(" ")) - 1
        left = min(left, first)
        right = max(right, last)
        if last < 0:
            if top == i:
                top += 1
            bottom += 1
        else:
            bottom = 0
    if len(pattern) == bottom:
        return []
    return [line[left:right + 1] for line in pattern[top:len(pattern) - bottom]]


# The cooking recipes the server has a block for, by recipe type -> recipe::Cooker.
COOKING = {"minecraft:smelting": "kSmelting", "minecraft:smoking": "kSmoking", "minecraft:blasting": "kBlasting",
           "minecraft:campfire_cooking": "kCampfire"}

# The crafting recipes whose result is worked out from what lies in the grid (the CustomRecipes, and DyeRecipe and
# ImbueRecipe): type -> (recipe::Kind, the fields that are ingredients, in the order of Crafting::ing). What each
# matches and makes is its class's, in item/recipes.cpp; a field the class does not read stops the generator.
SPECIAL_CRAFTING = {
    "minecraft:crafting_dye": ("kDye", ("target", "dye")),                               # DyeRecipe
    "minecraft:crafting_imbue": ("kImbue", ("source", "material")),                      # ImbueRecipe
    "minecraft:crafting_special_bannerduplicate": ("kBannerDuplicate", ("banner",)),     # BannerDuplicateRecipe
    "minecraft:crafting_special_bookcloning": ("kBookCloning", ("source", "material")),  # BookCloningRecipe
    "minecraft:crafting_special_firework_rocket": ("kFireworkRocket", ("shell", "fuel", "star")),
    # FireworkStarRecipe: the five shapes by FireworkExplosion.Shape id (none: kNoIngredient), then these
    "minecraft:crafting_special_firework_star": ("kFireworkStar", ("trail", "twinkle", "fuel", "dye")),
    "minecraft:crafting_special_firework_star_fade": ("kFireworkStarFade", ("target", "dye")),
    # MapExtendingRecipe: its constructor's pattern "###", "#x#", "###" - # the material, x the map
    "minecraft:crafting_special_mapextending": ("kMapExtending", ("map", "material")),
    "minecraft:crafting_special_repairitem": ("kRepairItem", ()),                        # RepairItemRecipe: any item
    "minecraft:crafting_special_shielddecoration": ("kShieldDecoration", ("banner", "target")),
    "minecraft:crafting_decorated_pot": ("kDecoratedPot", ("back", "left", "right", "front")),  # DecoratedPotRecipe
}


class Recipes:
    def __init__(self, v: dict, vanilla, static_regs: dict, item_tags: dict[str, list[int]], comp_ids: dict[str, int],
                 synced: dict[str, dict[str, int]], flatten_tags, game: dict):
        self.v = v
        self.game = game
        self.synced = synced              # the synchronized registries: path -> name -> id
        self.flatten_tags = flatten_tags  # gen.flatten_tags
        self.slot_displays = {n: e["protocol_id"] for n, e in static_regs["minecraft:slot_display"]["entries"].items()}
        self.vanilla = vanilla
        self.item_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:item"]["entries"].items()}
        self.potion_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:potion"]["entries"].items()}
        self.effect_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:mob_effect"]["entries"].items()}
        self.item_tags = item_tags
        self.comp_ids = comp_ids
        self.ingredients: dict[tuple, int] = {}
        self.patches: dict[bytes, int] = {}
        prefix = "data/minecraft/recipe/"
        # RecipeMap.create walks the recipe registry in registration order, and the loader
        # registers what ResourceManager.listResources hands it: a TreeMap by Identifier - path
        # order. The first recipe that matches wins, so the order is part of the data.
        self.raw = sorted((n[len(prefix):-5], json.loads(vanilla.zip.read(n))) for n in vanilla.names if n.startswith(prefix))

    def ingredient_items(self, ing, where: str) -> tuple:
        """Ingredient.CODEC: an item, a tag, or a list of items -> sorted item ids."""
        if isinstance(ing, str):
            if ing.startswith("#"):
                tag = ing[1:]
                if tag not in self.item_tags:
                    die(f"{where}: item tag #{tag} is missing")
                ids = self.item_tags[tag]
            else:
                ids = [self.item_ids[ing]]
        elif isinstance(ing, list) and all(isinstance(i, str) and not i.startswith("#") for i in ing):
            ids = [self.item_ids[i] for i in ing]
        else:
            die(f"{where}: ingredient {ing} is not an item, a tag or a list of items")
        if not ids:
            die(f"{where}: an ingredient nothing matches (Recipe.placementInfo: impossible to place)")
        return tuple(sorted(set(ids)))

    def ingredient(self, ing, where: str) -> int:
        return self.ingredients.setdefault(self.ingredient_items(ing, where), len(self.ingredients))

    def result(self, r, where: str) -> tuple[int, int, int]:
        """ItemStackTemplate -> (item id, count, patch index + 1)."""
        if isinstance(r, str):
            r = {"id": r}
        count = r.get("count", 1)
        if not 1 <= count <= 99:
            die(f"{where}: result count {count}")
        patch = 0
        comps = r.get("components")
        if comps:
            patch = self.patches.setdefault(self.patch(comps, where), len(self.patches)) + 1
        return self.item_ids[r["id"]], count, patch

    def patch(self, comps: dict, where: str) -> bytes:
        """A result's components as DataComponentPatch.STREAM_CODEC writes them: how many are set, how many are taken away,
        and each - the form in which a stack's patch lies in a packet, and in a display of the recipe book. (That the
        encoding is right the packs' reader says, which makes the same of the same files by the server's own codecs:
        tests/unit/packs/recipes_test.cpp.)"""
        added = bytearray()
        for name in sorted(comps):
            if name == "minecraft:suspicious_stew_effects":
                # SuspiciousStewEffects.STREAM_CODEC: a list of (effect id, duration); the Codec's
                # default duration is 160.
                value = bytearray(_varint(len(comps[name])))
                for e in comps[name]:
                    value += _varint(self.effect_ids[e["id"]]) + _varint(e.get("duration", 160))
            elif name == "minecraft:potion_contents" and set(comps[name]) == {"potion"}:
                # PotionContents.STREAM_CODEC: the potion if it has one, a colour, effects of its own, a name
                value = b"\1" + _varint(self.potion_ids[comps[name]["potion"]]) + b"\0\0\0"
            else:
                die(f"{where}: a recipe result with component {name}, which mcgen does not encode")
            added += _varint(self.comp_ids[name]) + value
        return bytes(_varint(len(comps)) + _varint(0) + added)

    def special(self, name: str, kind: str, r: dict, where: str) -> tuple:
        """A row of kCrafting for a recipe of SPECIAL_CRAFTING: its ingredients in the order the kind lists them, the
        result's item and count. a, b: a book's generations that may be copied (BookCloningRecipe.allowedGenerations,
        MinMaxBounds.Ints: 0 .. 1 when the recipe names none; the codec takes 0 .. 2); the width and height of the map's
        pattern."""
        kname, fields = SPECIAL_CRAFTING[kind]
        extra = {"kFireworkStar": {"shapes"}, "kBookCloning": {"allowed_generations"}}.get(kname, set())
        # (group, category, show_notification: what a recipe book shows - DyeRecipe's and ImbueRecipe's CommonInfo and
        # CraftingBookInfo)
        if not set(r) <= {"type", "result", "group", "category", "show_notification", *fields, *extra}:
            die(f"{where}: fields {sorted(set(r) - {'type', 'result', *fields, *extra})} that mcgen does not read")
        if set(fields) - set(r):
            die(f"{where}: no {sorted(set(fields) - set(r))}")
        ings = [self.ingredient(r[f], where) for f in fields]
        a = b = 0
        if kname == "kFireworkStar":
            shapes = {c["serialized"]: c["id"] for c in self.game["enums"]["net.minecraft.world.item.component.FireworkExplosion$Shape"]}
            if sorted(shapes.values()) != list(range(5)) or not set(r["shapes"]) <= set(shapes):
                die(f"{where}: shapes {sorted(r['shapes'])} against FireworkExplosion.Shape {shapes}")
            # findShape walks the recipe's map in its own order: shapes that share an item would make that order count
            seen: set[int] = set()
            for s in r["shapes"].values():
                items = set(self.ingredient_items(s, where))
                if items & seen:
                    die(f"{where}: two shapes take one item - the order of FireworkStarRecipe.shapes matters now")
                seen |= items
            by_id = {shapes[s]: self.ingredient(ing, where) for s, ing in r["shapes"].items()}
            ings = [by_id.get(i, 0xFFFF) for i in range(5)] + ings
        elif kname == "kMapExtending":
            m, x = ings[1], ings[0]
            ings, a, b = [m, m, m, m, x, m, m, m, m], 3, 3
        elif kname == "kBookCloning":
            g = r.get("allowed_generations", {"min": 0, "max": 1})
            g = {"min": g, "max": g} if isinstance(g, int) else g
            a, b = g.get("min", 0), g.get("max", 2)  # (an open end: as far as the codec's range goes)
            if not 0 <= a <= b <= 2:
                die(f"{where}: allowed generations {g}")
        if kname == "kRepairItem":
            item, count = 0, 1
        elif kname == "kMapExtending":
            # TransmuteResult: no id - the map's own item
            res = r["result"]
            if not set(res) <= {"id", "count"}:
                die(f"{where}: a map's result with {sorted(res)}")
            item, count = (self.item_ids[res["id"]] if "id" in res else 0), res.get("count", 1)
        else:
            item, count, patch = self.result(r["result"], where)
            if patch:
                die(f"{where}: a result with components of its own, which item/recipes.cpp does not put on")
        return (name, kname, a, b, 0, ings, item, count, 0)

    def dye_colors(self, cls: str, field: str) -> list[int]:
        """A ColorCollection of numbers that a class makes as it is loaded: by DyeColor id, the order of the record's fields."""
        from gen import pseudo_of
        m = re.search(rf"^\s+{field} = new ColorCollection\((.*)\);$", pseudo_of(self.v["id"], [cls], r"static \{\}"), re.M)
        found = [int(x) for x in re.findall(r"Integer\.valueOf\((-?\d+)\)", m.group(1))] if m else []
        if len(found) != 16:
            die(f"{cls}.{field}: not a ColorCollection of sixteen numbers")
        return found

    def dye_tables(self) -> str:
        """The dyes' colours by DyeColor's id, and the colour of each BannerItem (AbstractBannerBlock.getColor)."""
        colors = self.game["enums"]["net.minecraft.world.item.DyeColor"]
        if [c["id"] for c in colors] != list(range(16)):
            die("DyeColor is not sixteen colours by id")
        by_name = {c["name"]: c["id"] for c in colors}
        banners = []
        for name, it in self.game["items"].items():
            if it["class"][0] != "BannerItem":
                continue
            color = self.game["blocks"][it["block"]].get("fields", {}).get("color")
            if color not in by_name:
                die(f"banner {name}: its block has no colour")
            banners.append((self.item_ids[name], by_name[color], name))
        if len(banners) != 16:
            die(f"{len(banners)} banner items: read ShieldDecorationRecipe and BannerDuplicateRecipe again")
        banners.sort()
        diffuse = self.dye_colors("net.minecraft.util.CommonColors", "TEXTURE_TINT_COLORS")
        firework = self.dye_colors("net.minecraft.world.item.component.FireworkExplosion", "DEFAULT_COLOR_TINTS")
        return ("// CommonColors.TEXTURE_TINT_COLORS (what DyedItemColor.applyDyes mixes) and FireworkExplosion.DEFAULT_COLOR_TINTS (what a\n"
                "// firework star's colours are), by DyeColor id.\n"
                "inline constexpr unsigned kDyeDiffuse[16] = {" + ", ".join(hex(c & 0xFFFFFFFF) for c in diffuse) + "};\n"
                "inline constexpr unsigned kDyeFirework[16] = {" + ", ".join(hex(c) for c in firework) + "};\n"
                "// BannerItem.getColor: each banner item's colour (DyeColor id), ascending by item.\n"
                "struct BannerColor {\n    unsigned short item;\n    unsigned char color;\n};\n"
                "inline constexpr BannerColor kBannerColors[16] = {\n"
                + "".join(f"    {{{i}, {c}}},  // {n}\n" for i, c, n in banners) + "};\n\n")

    def build(self) -> dict:
        crafting = []   # (name, kind, a, b, extra, [ingredients], result, count, patch)
        cooking = []    # (name, type, ingredient, result, count, ticks, experience)
        stonecutting = []  # (name, ingredient, the ingredient as the recipe writes it, result, count)
        smithing = []      # (name, kind, template, base, addition, result item or trim pattern, count)
        brewing = []    # (name, input, reagent, the input's potions as bits, result, count, patch)
        skipped: dict[str, int] = {}
        sets: dict[str, set[int]] = {k: set() for k in (
            "smithing_base", "smithing_template", "smithing_addition", "furnace_input", "blast_furnace_input",
            "smoker_input", "campfire_input", "brewing_input", "brewing_reagent")}
        cooking_sets = {"minecraft:smelting": "furnace_input", "minecraft:blasting": "blast_furnace_input",
                        "minecraft:smoking": "smoker_input", "minecraft:campfire_cooking": "campfire_input"}

        for name, r in self.raw:
            kind = r["type"]
            where = f"recipe {name}"
            if kind == "minecraft:crafting_shaped":
                rows = shrink(r["pattern"])
                if not rows or len(rows) > 3 or len(rows[0]) > 3:
                    die(f"{where}: pattern {r['pattern']}")
                ings = []
                for row in rows:
                    for ch in row:
                        if ch == " ":
                            ings.append(0xFFFF)
                        elif ch not in r["key"]:
                            die(f"{where}: pattern symbol {ch!r} has no key")
                        else:
                            ings.append(self.ingredient(r["key"][ch], where))
                item, count, patch = self.result(r["result"], where)
                crafting.append((name, "kShaped", len(rows[0]), len(rows), 0, ings, item, count, patch))
            elif kind == "minecraft:crafting_shapeless":
                ings = [self.ingredient(i, where) for i in r["ingredients"]]
                if not 1 <= len(ings) <= 9:
                    die(f"{where}: {len(ings)} ingredients")
                item, count, patch = self.result(r["result"], where)
                crafting.append((name, "kShapeless", len(ings), 0, 0, ings, item, count, patch))
            elif kind == "minecraft:crafting_transmute":
                # TransmuteRecipe: one `input`, some `material`; the result is the input's stack
                # with another item (or its own) and its components kept.
                bounds = r.get("material_count", {"min": 1, "max": 1})  # DEFAULT_MATERIAL_COUNT
                if isinstance(bounds, int):
                    bounds = {"min": bounds, "max": bounds}
                lo, hi = bounds.get("min", 1), bounds.get("max", 8)
                if not 1 <= lo <= hi <= 8:
                    die(f"{where}: material count {bounds}")
                res = r["result"]
                res = {"id": res} if isinstance(res, str) else res
                if "components" in res:
                    die(f"{where}: a transmute result with components of its own")
                item = self.item_ids[res["id"]] if "id" in res else 0  # TransmuteResult: no id = keep the input's item
                count = res.get("count", 1)
                ings = [self.ingredient(r["input"], where), self.ingredient(r["material"], where)]
                crafting.append((name, "kTransmute", lo, hi, 1 if r.get("add_material_count_to_result") else 0,
                                 ings, item, count, 0))
            elif kind in SPECIAL_CRAFTING:
                crafting.append(self.special(name, kind, r, where))
            elif kind.startswith("minecraft:crafting_"):
                die(f"{where}: a crafting recipe of the type {kind}, which mcgen does not know: read its class in the jar")
            elif kind in cooking_sets:
                items = self.ingredient_items(r["ingredient"], where)
                sets[cooking_sets[kind]].update(items)
                if kind in COOKING:
                    item, count, patch = self.result(r["result"], where)
                    ticks = r.get("cookingtime", 200)
                    if patch or not 1 <= ticks <= 0x7FFF:
                        die(f"{where}: a cooking result with components, or a cooking time of {ticks}")
                    cooking.append((name, COOKING[kind], self.ingredient(r["ingredient"], where), item, count, ticks,
                                    float(r.get("experience", 0.0))))
                else:
                    skipped[kind] = skipped.get(kind, 0) + 1
            elif kind == "minecraft:stonecutting":
                # StonecutterRecipe (a SingleItemRecipe): one ingredient, a result that is a plain stack.
                item, count, patch = self.result(r["result"], where)
                if patch:
                    die(f"{where}: a stonecutting result with components")
                stonecutting.append((name, self.ingredient(r["ingredient"], where), r["ingredient"], item, count))
            elif kind in ("minecraft:smithing_transform", "minecraft:smithing_trim"):
                # RecipeManager.RECIPE_PROPERTY_SETS: what a smithing recipe names, slot by slot.
                sets["smithing_base"].update(self.ingredient_items(r["base"], where))
                for field, name_of_set in (("addition", "smithing_addition"), ("template", "smithing_template")):
                    if field in r:
                        sets[name_of_set].update(self.ingredient_items(r[field], where))
                ings = [self.ingredient(r[f], where) if f in r else 0xFFFF for f in ("template", "base", "addition")]
                if kind == "minecraft:smithing_transform":
                    # SmithingTransformRecipe: TransmuteRecipe.createWithOriginalComponents(result, base) - the
                    # result's item and count with the components of the base.
                    res = r["result"]
                    res = {"id": res} if isinstance(res, str) else res
                    if "components" in res:
                        die(f"{where}: a smithing result with components of its own")
                    smithing.append((name, "kSmithTransform", *ings, self.item_ids[res["id"]], res.get("count", 1)))
                else:
                    # SmithingTrimRecipe: all three are named, and the result is the base with a trim of `pattern`.
                    pattern = r["pattern"]
                    if 0xFFFF in ings or pattern not in self.synced["trim_pattern"]:
                        die(f"{where}: a trim recipe without one of its three ingredients, or of an unknown pattern")
                    smithing.append((name, "kSmithTrim", *ings, self.synced["trim_pattern"][pattern], 1))
            else:
                # Property sets are sent whatever the server crafts: a client's screens ask them.
                if kind == "minecraft:brewing":
                    sets["brewing_input"].update(self.ingredient_items(r["input"]["item"], where))
                    sets["brewing_reagent"].update(self.ingredient_items(r["reagent"]["item"], where))
                    # BrewingRecipe: `input` and `reagent` are PotionIngredients - an ingredient, and for the input the
                    # one potion its contents must be (PotionsPredicate.potions) - and `output` an ItemStackTemplate.
                    # (What else such a predicate may ask the packs' reader reads: server/packs/read/recipes.cpp.)
                    inp, reagent = r["input"], r["reagent"]
                    if (set(r) != {"type", "input", "reagent", "output"} or set(inp) != {"item", "potion_contents"} or
                            set(inp["potion_contents"]) != {"potions"} or not isinstance(inp["potion_contents"]["potions"], str) or
                            inp["potion_contents"]["potions"].startswith("#") or set(reagent) != {"item"}):
                        die(f"{where}: a brewing recipe that is more than a bottle of one potion and a reagent")
                    ings = [self.ingredient(inp["item"], where), self.ingredient(reagent["item"], where)]
                    brewing.append((name, *ings, 1 << self.potion_ids[inp["potion_contents"]["potions"]],
                                    *self.result(r["output"], where)))
                    continue
                skipped[kind] = skipped.get(kind, 0) + 1
        if not crafting or {c[1] for c in cooking} != set(COOKING.values()):
            die("no crafting recipes in the jar, or none of one of the cooking kinds: the recipe directory moved")
        if not brewing:
            die("no brewing recipes in the jar: the recipe directory moved")
        for tag in ("brewing_potion_inputs",):
            if tag not in self.item_tags and "minecraft:" + tag not in self.item_tags:
                die(f"the item tag #{tag} is gone: read PotionIngredient.isPotionInput again")
        if not stonecutting or {s[1] for s in smithing} != {"kSmithTransform", "kSmithTrim"}:
            die("no stonecutting recipes in the jar, or none of one of the smithing kinds: the recipe directory moved")
        if len(self.potion_ids) > 64:
            die("more than 64 potions: Brewing::input_potions has a bit for each")
        return {"crafting": crafting, "cooking": cooking, "skipped": skipped, "sets": sets, "stonecutting": stonecutting,
                "smithing": smithing, "brewing": brewing}

    def ingredient_set(self, items) -> int:
        """A set of items as an ingredient of its own (or the one that already lists them)."""
        return self.ingredients.setdefault(tuple(sorted(set(items))), len(self.ingredients))

    def stations(self) -> str:
        """What the loom, the grindstone and the cartography table ask of tags and registries."""
        named = gen_tags.tags.named
        o = [named("kLoomDyes", "item", "loom_dyes", "LoomMenu.isDyeItem, isPatternItem."), named("kLoomPatterns", "item", "loom_patterns"),
             named("kExtendableMaps", "item", "extendable_maps", "CartographyTableMenu."), "\n"]
        # Enchantment.getMinCost(level): "minCost.calculate(level)" = base + perLevelAboveFirst * (level - 1) - what a
        # grindstone pays out for; and #curse, which it leaves on.
        enchantments = self.synced["enchantment"]
        costs = []
        for name in sorted(enchantments, key=enchantments.get):
            e = json.loads(self.vanilla.zip.read(f"data/minecraft/enchantment/{name.split(':', 1)[-1]}.json"))
            cost = e["min_cost"]
            if set(cost) != {"base", "per_level_above_first"}:
                die(f"enchantment {name}: min_cost {cost}")
            costs.append(f"{{{cost['base']}, {cost['per_level_above_first']}}}")
        o.append("// Enchantment.Cost minCost of every enchantment, by id: {base, perLevelAboveFirst}.\n"
                 f"inline constexpr int kEnchantmentMinCost[{len(costs)}][2] = {{\n    " + ", ".join(costs) + "\n};\n" +
                 named("kCurses", "enchantment", "curse", "What is red, and what a grindstone leaves on.") + "\n")
        return "".join(o)

    def emit(self, header: str, packets: dict) -> dict:
        b = self.built = self.build()   # (gen_recipe_book.py goes by its rows)
        stations = self.stations()   # (before the ingredients are written out: it makes some)
        ings = sorted(self.ingredients, key=self.ingredients.get)
        if len(ings) >= 0xFFFF:
            die("too many distinct ingredients for 16-bit ids")
        o = [header, """
#include "tag_sets.hpp"

// Recipes of the vanilla data pack (data/minecraft/recipe), reduced to what the server matches:
// an ingredient is a sorted list of item ids, a result an item, a count and - rarely - components.
// Every table is in the order RecipeManager looks recipes up in (by id): the first match - of its type, for a cooking
// recipe - wins.
// These are the program's own. A world whose data packs say something of recipes has others of the same shape
// (item/recipe_tables.hpp, which is what includes this; server/packs/read/recipes.cpp makes them).
namespace proto::gen::recipe {

inline constexpr unsigned short kNoIngredient = 0xFFFF;  // an empty cell of a shaped pattern, a field a recipe has not
// The recipe's class. After kTransmute: the recipes whose result is worked out from the grid (item/recipes.cpp).
enum Kind : unsigned char {
    kShaped, kShapeless, kTransmute,
    kDye, kImbue, kBannerDuplicate, kBookCloning, kFireworkRocket, kFireworkStar, kFireworkStarFade, kMapExtending,
    kRepairItem, kShieldDecoration, kDecoratedPot,
};

struct Crafting {
    unsigned char kind;
    unsigned char a, b;        // shaped: width, height. shapeless: ingredient count, -. transmute: min, max material count.
                               // book cloning: the generations that may be copied, min and max. map extending: 3, 3
    unsigned char extra;       // transmute: 1 = the material count is added to the result's count
    // shaped and map extending: row by row. shapeless: the ingredients. transmute: input, material. dye: target, dye.
    // imbue: source, material. banner duplicate: banner. book cloning: source, material. firework rocket: shell, fuel,
    // star. firework star: the shapes by FireworkExplosion.Shape id, trail, twinkle, fuel, dye. firework star fade:
    // target, dye. shield decoration: banner, target. decorated pot: back, left, right, front. Then kNoIngredient.
    unsigned short ing[9];
    unsigned short result;     // item id; transmute and map extending: 0 = the input's own item
    unsigned short patch;      // the result's components: index into kPatchFirst + 1, 0 = none
    unsigned char count;       // 0: what it makes is no stack (ItemStackTemplate.create), though it matches
    bool operator==(const Crafting&) const = default;
};
// RecipeType of an AbstractCookingRecipe: what a furnace, a smoker and a blast furnace cook.
enum Cooker : unsigned char { kSmelting, kSmoking, kBlasting, kCampfire, kCookers };
struct Cooking {
    unsigned short ingredient, result, patch;
    unsigned char count;
    unsigned char type;        // a Cooker
    int ticks;                 // cookingtime
    float experience;
    bool operator==(const Cooking&) const = default;
};

"""]
        first = [0]
        for items in ings:
            first.append(first[-1] + len(items))
        o.append(f"// Ingredient i accepts the items kIngredientItems[kIngredientFirst[i] .. kIngredientFirst[i + 1]), ascending.\n"
                 f"inline constexpr unsigned kIngredientCount = {len(ings)};\n"
                 f"inline constexpr unsigned kIngredientFirst[{len(first)}] = {{\n    ")
        o.append(", ".join(str(x) for x in first))
        o.append(f"\n}};\ninline constexpr unsigned short kIngredientItems[{first[-1]}] = {{\n    ")
        o.append(", ".join(str(i) for items in ings for i in items))
        o.append("\n};\n\n")
        patches = sorted(self.patches, key=self.patches.get)
        pfirst = [0]
        for p in patches:
            pfirst.append(pfirst[-1] + len(p))
        o.append("// Result components, each as DataComponentPatch.STREAM_CODEC writes a patch (the form\n"
                 "// item::nested_patch reads): kPatchBytes[kPatchFirst[i] .. kPatchFirst[i + 1]).\n"
                 f"inline constexpr unsigned kPatchCount = {len(patches)};\n"
                 f"inline constexpr unsigned kPatchFirst[{len(pfirst)}] = {{" + ", ".join(str(x) for x in pfirst) + "};\n"
                 f"inline constexpr unsigned char kPatchBytes[{max(pfirst[-1], 1)}] = {{\n    ")
        o.append(", ".join(str(x) for p in patches for x in p) or "0")
        o.append("\n};\n\n")
        o.append(f"inline constexpr unsigned kCraftingCount = {len(b['crafting'])};\n"
                 f"inline constexpr Crafting kCrafting[kCraftingCount] = {{\n")
        for name, kind, a, bb, extra, ing, item, count, patch in b["crafting"]:
            cells = ", ".join("kNoIngredient" if i == 0xFFFF else str(i) for i in ing + [0xFFFF] * (9 - len(ing)))
            o.append(f"    {{{kind}, {a}, {bb}, {extra}, {{{cells}}}, {item}, {patch}, {count}}},  // {name}\n")
        o.append(f"}};\n\ninline constexpr unsigned kCookingCount = {len(b['cooking'])};\n"
                 f"inline constexpr Cooking kCooking[kCookingCount] = {{\n")
        for name, kind, ing, item, count, ticks, xp in b["cooking"]:
            o.append(f"    {{{ing}, {item}, 0, {count}, {kind}, {ticks}, {_cfloat32(xp)}}},  // {name}\n")
        o.append("};\n\n")
        # ---- brewing
        o.append("// BrewingRecipe (data/minecraft/recipe/brewing): of a bottle and a reagent, each an ingredient and - PotionIngredient's\n"
                 "// potion_contents, a PotionsPredicate - what its POTION_CONTENTS are asked, what is made (ItemStackTemplate.create).\n"
                 "enum Asks : unsigned char {\n"
                 "    kOfInput = 1, kOfReagent = 2,                 // it is asked at all: one without contents is none\n"
                 "    kInputPotion = 4, kReagentPotion = 8,         // ...its potion is one of those below\n"
                 "};\n"
                 "struct Brewing {\n    unsigned short input, reagent, result, patch;\n    unsigned char count;\n"
                 "    unsigned char asks;           // of Asks\n"
                 "    unsigned short input_test, reagent_test;  // what no bit says (`effects`): item::Recipes::tests, and one; 0: nothing\n"
                 "    unsigned long long input_potions, reagent_potions;  // a bit a potion (minecraft:potion)\n"
                 "    bool operator==(const Brewing&) const = default;\n};\n"
                 f"inline constexpr unsigned kBrewingCount = {len(b['brewing'])};\n"
                 f"inline constexpr Brewing kBrewing[kBrewingCount] = {{\n")
        for name, inp, reagent, potions, item, count, patch in b["brewing"]:
            o.append(f"    {{{inp}, {reagent}, {item}, {patch}, {count}, kOfInput | kInputPotion, 0, 0, {potions:#x}, 0}},  // {name}\n")
        o.append("};\n")
        o.append(gen_tags.tags.named("kPotionInputs", "item", "brewing_potion_inputs",
                                     "What goes into a brewing stand's bottle slots beside the input of some recipe.") + "\n")
        o.append("// StonecutterRecipe, in the order RecipeManager.finalizeRecipeLoading lists them (by id): the recipes of an\n"
                 "// input are the rows whose ingredient takes it, and a client's button names one by its place among those.\n"
                 "struct Stonecutting {\n    unsigned short ingredient, result, patch;\n    unsigned char count;\n"
                 "    bool operator==(const Stonecutting&) const = default;\n};\n"
                 f"inline constexpr unsigned kStonecuttingCount = {len(b['stonecutting'])};\n"
                 "inline constexpr Stonecutting kStonecutting[kStonecuttingCount] = {\n")
        for name, ing, _, item, count in b["stonecutting"]:
            o.append(f"    {{{ing}, {item}, 0, {count}}},  // {name}\n")
        o.append("};\n\n"
                 "// SmithingTransformRecipe and SmithingTrimRecipe, in the order RecipeManager looks them up in: the first\n"
                 "// whose three ingredients take the three stacks wins. An ingredient that is kNoIngredient wants its slot empty.\n"
                 "enum SmithKind : unsigned char { kSmithTransform, kSmithTrim };\n"
                 "struct Smithing {\n    unsigned char kind, count;\n    unsigned short tmpl, base, addition;\n"
                 "    unsigned short result;  // transform: the item. trim: the pattern (minecraft:trim_pattern)\n    unsigned short patch;\n"
                 "    bool operator==(const Smithing&) const = default;\n};\n"
                 f"inline constexpr unsigned kSmithingCount = {len(b['smithing'])};\n"
                 "inline constexpr Smithing kSmithing[kSmithingCount] = {\n")
        for name, kind, tmpl, base, addition, result, count in b["smithing"]:
            cells = ", ".join("kNoIngredient" if i == 0xFFFF else str(i) for i in (tmpl, base, addition))
            o.append(f"    {{{kind}, {count}, {cells}, {result}, 0}},  // {name}\n")
        o.append("};\n\n")
        o.append(stations)
        o.append(self.dye_tables())
        o.append("}  // namespace proto::gen::recipe\n")

        # ClientboundUpdateRecipesPacket: Map<ResourceKey<RecipePropertySet>, RecipePropertySet>
        # (count, then key + a list of item ids), then the stonecutter recipes
        # (SelectableRecipe.SingleInputSet.noRecipeCodec): a list of
        #   Ingredient.CONTENTS_STREAM_CODEC  ByteBufCodecs.holderSet: 0 and the tag's name for a tag, else the
        #                                     count + 1 and the items
        #   SlotDisplay.STREAM_CODEC          StonecutterRecipe.resultDisplay(): an ItemStackSlotDisplay - its type's id,
        #                                     then ItemStackTemplate.STREAM_CODEC (item, count, a patch of nothing)
        pid = packets["play"]["clientbound"]["minecraft:update_recipes"]["protocol_id"]
        body = bytearray(_varint(pid))
        body += _varint(len(b["sets"]))
        for key in sorted(b["sets"]):
            body += _str(f"minecraft:{key}") + _varint(len(b["sets"][key]))
            for i in sorted(b["sets"][key]):
                body += _varint(i)
        body += _varint(len(b["stonecutting"]))
        for name, _, ing, item, count in b["stonecutting"]:
            if isinstance(ing, str) and ing.startswith("#"):
                body += _varint(0) + _str(ing[1:] if ":" in ing else f"minecraft:{ing[1:]}")
            else:
                ids = [self.item_ids[i] for i in ([ing] if isinstance(ing, str) else ing)]
                body += _varint(len(ids) + 1) + b"".join(_varint(i) for i in ids)
            body += _varint(self.slot_displays["minecraft:item_stack"]) + _varint(item) + _varint(count) + _varint(0) + _varint(0)
        stats = {"crafting": len(b["crafting"]), "cooking": len(b["cooking"]), "recipes_skipped": sum(b["skipped"].values()),
                 "stonecutting": len(b["stonecutting"]), "smithing": len(b["smithing"]), "brewing": len(b["brewing"])}
        return {"recipes.hpp": "".join(o), "update_recipes.bin": bytes(body), "_stats": stats}


def _cfloat32(x: float) -> str:
    f = struct.unpack("f", struct.pack("f", x))[0]
    for digits in range(1, 10):
        r = f"{x:.{digits}g}"
        if struct.unpack("f", struct.pack("f", float(r)))[0] == f:
            return (r if ("." in r or "e" in r) else r + ".0") + "f"
    die(f"cannot print {x!r} as a float")


# ----------------------------------------------------------------------------- static ids

def emit_static_ids(header: str, static_regs: dict) -> str:
    def ids(reg: str) -> dict[str, int]:
        return {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs[f"minecraft:{reg}"]["entries"].items()}

    def ident(name: str) -> str:
        return "k" + "".join(p[:1].upper() + p[1:] for p in name.replace(".", "_").split("_") if p)

    o = [header, "\n#include <string_view>\n\n// Ids of static registries (Mojang's registries.json) that the server names in packets.\n"
                 "namespace proto::gen {\n"]
    for ns, reg, names in (("menu", "menu", None), ("block_entity_type", "block_entity_type", None),
                           ("sound", "sound_event", None), ("particle", "particle_type", None),
                           ("debug_subscription", "debug_subscription", None), ("game_event", "game_event", None),
                           ("villager_type", "villager_type", None), ("villager_profession", "villager_profession", None),
                           ("recipe_display", "recipe_display", None), ("slot_display", "slot_display", None),
                           ("recipe_book_category", "recipe_book_category", None)):
        table = ids(reg)
        o.append(f"\nnamespace {ns} {{  // minecraft:{reg}\n")
        for name in sorted(table, key=table.get) if names is None else names:
            if name not in table:
                die(f"minecraft:{reg} has no entry {name}: it was renamed, find what the server should send now")
            o.append(f"inline constexpr unsigned {ident(name)} = {table[name]};\n")
        if names is None:
            o.append(f"inline constexpr unsigned kCount = {len(table)};\n")
        # By id: what a saved block entity names its type by ("id": "minecraft:chest"), what a villager says of itself (VillagerData),
        # what a sculk sensor has heard (VibrationInfo).
        if ns in ("block_entity_type", "villager_type", "villager_profession", "game_event"):
            if sorted(table.values()) != list(range(len(table))):
                die(f"minecraft:{reg}: protocol ids are not 0..n-1")
            o.append("inline constexpr std::string_view kNames[kCount] = {\n")
            o.extend(f'    "minecraft:{name}",\n' for name in sorted(table, key=table.get))
            o.append("};\n")
        o.append(f"}}  // namespace {ns}\n")
    o.append("\n}  // namespace proto::gen\n")
    return "".join(o)
