# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what entity physics reads off a block state and off an entity type.

Emitted (included by src/world/collide.cpp and src/phys/):
  physics.hpp        kState (one byte a block state: which kind of collision shape, whether it
                     reaches out of its block, which material), kMaterials (friction, speed, jump
                     and bounce factors, and what the block does to an entity in or on it),
                     kShapes / kShapeCoords / kShapeCells (collision shapes as vanilla holds them:
                     a grid of cells, some of them full), kEntity (how each entity type moves)
  state_physics.bin  kState
  state_physics_tags.bin  kTagged

A collision shape in vanilla is not a list of boxes but a VoxelShape: per axis a list of
coordinates, and a bit per cell of the grid they cut. The grid is what an entity collides with
(VoxelShape.collideX walks cells), what it may step up to (every y coordinate is a candidate),
and it has more lines than the boxes have faces: Shapes.create makes a box whose corners are
multiples of 1/8 a regular grid of 1, 2, 4 or 8 cells an axis (soul sand is 1 x 8 x 1, seven
cells full), and where shapes were joined (Shapes.or) the grid may keep lines no box ends on (a
piston's head is 8 x 8 x 4 cells, a straw bed has five layers). So the grids are not rebuilt
from the boxes: the extractor writes each shape's own coordinates and cells (blockdata.json,
`collision_grids`), and they are emitted as they are.
"""
from __future__ import annotations

import math
import re
import struct
import zipfile

import gen_tags
import mcgen
import pseudo
from mcgen import die, jar_for

# Block hooks that act on an entity. A placeable block may only override them in a class listed
# here: (hook, declaring class) -> the Material field that stands for it, or None when what the
# hook does is not for an entity's physics to do (a sound, a block that is trampled).
ENTITY_HOOKS = ("entityInside", "stepOn", "fallOn", "bounceOn", "getEntityInsideCollisionShape", "getFriction", "getSpeedFactor",
                "getJumpFactor", "getBounceRestitution", "getFallDistanceReduction")
PORTED_ENTITY_HOOKS = {
    ("entityInside", "WebBlock"): "kInsideWeb",        # Entity.makeStuckInBlock
    ("entityInside", "HoneyBlock"): "kInsideHoney",    # sliding down its side
    ("stepOn", "SlimeBlock"): "kStepSlime",            # slows what walks on it
    ("fallOn", "SlimeBlock"): "kFallSlime",            # no fall damage
    ("fallOn", "HayBlock"): "kFallHay",                # a fifth of the fall damage
    ("fallOn", "HoneyBlock"): "kFallHoney",            # a fifth of it, a sound and particles (not sent)
    ("stepOn", "MagmaBlock"): "kHotFloor",             # burns the living
    ("entityInside", "CactusBlock"): "kInsideCactus",
    ("entityInside", "PitcherCropBlock"): None,        # a ravager breaks it: its own code asks (phys::cells_passed)
    ("entityInside", "PowderSnowBlock"): "kInsidePowderSnow",   # holds, freezes, puts out (and is gone under what burns)
    ("fallOn", "PowderSnowBlock"): None,                        # no hurt, the thud alone (FALL_ON: kFallPowderSnow)
    # ...to what has fallen far it is the nine tenths of the block that hold that up (phys::check_inside_leg)
    ("getEntityInsideCollisionShape", "PowderSnowBlock"): None,
    ("entityInside", "SweetBerryBushBlock"): "kInsideBerryBush",
    ("fallOn", "PointedDripstoneBlock"): None,         # a tip that stands hurts the more (a state's: kFallStalagmite, below)
    ("fallOn", "IcicleBlock"): None,                   # the same
    ("stepOn", "BrittleIceBlock"): "kStepTold",        # it cracks under what lives
    ("fallOn", "FarmlandBlock"): None,                 # trampled into dirt (Game::fall_on: kFallFarmland), then Block's
    ("fallOn", "TurtleEggBlock"): None,                # an egg breaks, one time in three (Game::fall_on: kFallTurtleEgg), then Block's
    ("stepOn", "TurtleEggBlock"): "kStepTold",         # an egg breaks, one time in a hundred (Body::stepped)
    ("bounceOn", "ShelfMushroomBlock"): "kBounceTold", # it is heard (Game::fall_on)
    ("entityInside", "FrogspawnBlock"): None,          # a falling block breaks it: not done (a falling block is told of no block)
    ("entityInside", "BubbleColumnBlock"): "kInsideBubblesUp",   # carried up, or down (Entity.onInsideBubbleColumn)
    ("entityInside", "WitherRoseBlock"): "kInsideWitherRose",    # what lives withers in it (Body::hurts: kInWitherRose)
    ("entityInside", "EyeblossomBlock"): "kInsideTold",    # a bee is poisoned in one that is open (Game::entity_inside)
    ("entityInside", "BigDripleafBlock"): "kInsideTold",   # what stands on the leaf tilts it (Game::entity_inside)
    ("entityInside", "LilyPadBlock"): "kInsideTold",   # a boat breaks it (Game::entity_inside)
    ("stepOn", "RedStoneOreBlock"): "kStepTold",       # it lights up (Body::stepped)
    ("stepOn", "SculkSensorBlock"): "kStepTold",       # it hears it (Body::stepped)
    ("stepOn", "SculkShriekerBlock"): "kStepTold",
    ("entityInside", "CropBlock"): None,               # ...and this (server/mobs/mob_ravager.cpp)
    ("entityInside", "ButtonBlock"): "kInsideTold",    # an arrow presses a wooden one (ButtonBlock.checkPressed)
    ("entityInside", "BasePressurePlateBlock"): "kInsideTold",   # the block is told what is in it (Body::told)
    ("entityInside", "TripWireBlock"): "kInsideTold",
    ("entityInside", "HopperBlock"): "kInsideTold",    # an item in its bowl is taken in (HopperBlockEntity.entityInside)
    ("entityInside", "CampfireBlock"): "kInsideTold",  # what lives is burnt by one that is lit (Game::entity_inside)
    ("entityInside", "DetectorRailBlock"): "kInsideTold",   # a minecart in it presses it (Game::entity_inside)
    # A cauldron with something in it: what burns in its water or snow is put out - and takes a level of it
    # (Body::melted) - and its lava is lava. Only to what meets the cauldron's own shape with what it holds, as
    # high as that stands (getEntityInsideCollisionShape: phys::check_inside_leg has the boxes, and reads the
    # level off the state - a kind a level would be more materials than kState has bits for).
    ("entityInside", "LayeredCauldronBlock"): "kInsideCauldron",
    ("getEntityInsideCollisionShape", "LayeredCauldronBlock"): None,
    ("entityInside", "LavaCauldronBlock"): "kInsideLavaCauldron",
    ("getEntityInsideCollisionShape", "LavaCauldronBlock"): None,
    # A fire: lit, and burnt by a point - by two in soul fire, which phys tells by the state (kSoulFire below: a
    # kind of its own would be one material more than kState has bits for).
    ("entityInside", "BaseFireBlock"): "kInsideFire",
    # ...which asks again by its own shape (TripWireBlock.checkPressed: the entities in its bounds) - Game::entity_inside.
    ("getEntityInsideCollisionShape", "TripWireBlock"): None,
}
# What hurts: read off these classes for every block, placeable or not - the world's generator
# puts a cactus where no player can, and what lives is pricked by it all the same.
#   Block.fallOn, the classes with their own (how far the fall counts, and what for):
FALLS = ["kFallPlain", "kFallHay", "kFallHoney", "kFallSlime", "kFallStalagmite", "kFallPowderSnow", "kFallFarmland",
         "kFallTurtleEgg"]
FALL_ON = {"HayBlock": "kFallHay", "HoneyBlock": "kFallHoney", "SlimeBlock": "kFallSlime", "PowderSnowBlock": "kFallPowderSnow",
           "PointedDripstoneBlock": "kFallPlain", "IcicleBlock": "kFallPlain",   # (but its tip, pointing up: kFallStalagmite below)
           "FarmlandBlock": "kFallFarmland",    # (trampled first, by what is large enough: Game::trample - then Block's)
           "TurtleEggBlock": "kFallTurtleEgg"}  # (an egg may break under what is no zombie: Game::fall_on - then Block's)
#   Block.stepOn: of what an entity's health or speed is concerned by
STEP_ON = {"SlimeBlock": "kStepSlime", "MagmaBlock": "kHotFloor", "RedStoneOreBlock": "kStepTold", "TurtleEggBlock": "kStepTold",
           "SculkSensorBlock": "kStepTold", "SculkShriekerBlock": "kStepTold", "BrittleIceBlock": "kStepTold"}
#   BlockBehaviour.entityInside
HURTS_INSIDE = {"CactusBlock": "kInsideCactus", "SweetBerryBushBlock": "kInsideBerryBush", "PowderSnowBlock": "kInsidePowderSnow",
                "BubbleColumnBlock": "kInsideBubblesUp",
                "WitherRoseBlock": "kInsideWitherRose",   # (one that drags down: a state's, below)
                "LayeredCauldronBlock": "kInsideCauldron", "LavaCauldronBlock": "kInsideLavaCauldron",
                "BaseFireBlock": "kInsideFire"}           # (fire and soul fire: phys tells them apart by the state)
#   ...and what is told of who is in it whether or not a hand can place it: the portals, which commands, a fire in a
#   frame and the eyes of a frame set (Game::entity_inside hands what is in one on). The end portal's shape is a slab
#   from six sixteenths to twelve (EndPortalBlock.getEntityInsideCollisionShape: its getShape, "Block.column(16.0,
#   6.0, 12.0)") - what does not meet it is not in it: phys::check_inside_leg, by the block's one state (kEndPortal).
TOLD_INSIDE = {"NetherPortalBlock": "kInsideTold", "EndPortalBlock": "kInsideTold", "EndGatewayBlock": "kInsideTold"}
# Classes whose getCollisionShape override returns one shape whoever asks (read in the jar).
CONSTANT_COLLISION_SHAPE = {"LecternBlock",           # (its foot and its post, whichever way it faces)
                            "SculkShriekerBlock",     # (its lower half: "SHAPE_COLLISION")
                            "SoulSandBlock", "MudBlock", "GrindstoneBlock",  # (the shape of its state)
                            "HoneyBlock", "CrossCollisionBlock", "WallBlock",
                            "SkullBlock",              # (a piglin's head is wider: by its type, a field of the block)
                            "WallHangingSignBlock",    # (the plank it hangs from, by its axis)
                            "FenceGateBlock",          # (none while it is open, by its axis shut)
                            "CactusBlock",
                            "SnowLayerBlock",          # (a layer lower than its outline, by its layers)
                            "MossyCarpetBlock",        # (the base's, or none without one)
                            "ComposterBlock",          # (the empty one's, however full)
                            "PitcherCropBlock",        # (the lower half's bulb, larger from its first age; none of the upper)
                            "BigDripleafBlock",        # (the leaf alone, lower the more it tilts, and none at the last)
                            "BellBlock"}               # (getVoxelShape: by how it hangs and which way it faces)
# ...and the ones whose getCollisionShape is one shape moved by where the block stands ("SHAPE.move(state.getOffset(pos))";
# they are `dynamicShape`): the collision query moves it (world::block_collisions, by physics::kMovedShape).
MOVED_COLLISION_SHAPE = {"BambooStalkBlock"}
# ...and the ones that say so of their getShape and have no getCollisionShape of their own - the collision shape is the
# outline then (BlockBehaviour.getCollisionShape): a speleothem, a box by how thick it is there.
MOVED_SHAPE = {"SpeleothemBlock"}


def moves_its_shape(hooks: dict) -> bool:
    return hooks.get("getCollisionShape") in MOVED_COLLISION_SHAPE or (
        "getCollisionShape" not in hooks and hooks.get("getShape") in MOVED_SHAPE)
# ...and the one whose shape is as who asks has it (world::Who, in every collision query): nothing in the table.
# Scaffolding: its whole shape to nobody in particular and to who is above it (what the table has), the floor of
# a piece that hangs to who is in it, else nothing (MATERIAL_FLAGS: kAskedShape; world::block_collisions).
ASKED_COLLISION_SHAPE = {"PowderSnowBlock", "ScaffoldingBlock",
                         # ...and what a piston is moving: its block entity's (where the block is on its way) - nothing in
                         # the table, world::block_collisions asks the dimension (kMovingShape, Dimension::moving_shape).
                         "MovingPistonBlock"}
# The blocks whose isSuffocating Blocks says itself (Blocks.never, Blocks.always, NOT_CLOSED_SHULKER, NOT_EXTENDED_PISTON): by class, by name, or by
# the last word of it.
OWN_SUFFOCATING = {"ShulkerBoxBlock", "PistonBaseBlock", "MovingPistonBlock", "leaves", "glass", "grate", "mangrove_roots", "farmland", "soul_sand",
                   "dirt_path", "mud"}
# ...and the classes whose shape is their block entity's and changes while it stands: what a piston is moving, and
# a shulker box (ShulkerBoxBlock.getShape: the box with its lid as far up as it is; the table has it shut, a whole
# block). Their material says so (kMovingShape), and a collision query that meets one asks the dimension for the
# shape it has just now - none there: the table's.
MOVING_SHAPE = {"MovingPistonBlock", "ShulkerBoxBlock"}

# What of it is a tag's to say, a bit each in kTagged[state] - apart from the material, for a data pack may put any block in any of them.
TAG_FLAGS = [
    ("kFence", "fences", "an entity on it stands on it even 0.2 blocks down (Entity.getOnPos)"),
    ("kWallOrGate", "walls", "...or a FenceGateBlock: the same at any depth"),
    ("kSuppressesBounce", "suppresses_bounce", "nothing bounces off it (honey)"),
    ("kClimbable", "climbable", "LivingEntity.onClimbable"),
    ("kFallResetting", "fall_damage_resetting", "a fast fall through it starts over"),
    ("kGlideThrough", "can_glide_through", "...of what can be climbed: who glides does not hold on to it (LivingEntity.onClimbable)"),
]
MATERIAL_FLAGS = [
    ("kStepSlime", 0x20, "SlimeBlock.stepOn: what stands on it nearly still loses most of its horizontal speed"),
    ("kOwnSpeedFactor", 0x40, "the block of water, a bubble column: what is in it is slowed by it alone, whatever is under it "
                              "(Entity.getBlockSpeedFactor)"),
    ("kHotFloor", 0x80, "MagmaBlock.stepOn: what lives and stands on it, not carefully, is burnt"),
    ("kAskedShape", 0x200, "ScaffoldingBlock.getCollisionShape: the shape the table has is what it is to who is above it"),
    ("kStepTold", 0x100, "RedStoneOreBlock / TurtleEggBlock / SculkSensorBlock / SculkShriekerBlock.stepOn: the block is told "
                         "what stands on it (Body::stepped) - of who does so carefully too, which the first two do not mind"),
    ("kBounceTold", 0x400, "ShelfMushroomBlock.bounceOn: what lives and comes down on it is heard to bounce"),
    ("kMovingShape", 0x800, "MovingPistonBlock, ShulkerBoxBlock: its collision shape is its block entity's, which the "
                            "dimension knows while it is not the table's (Dimension::moving_shape)"),
]
OWN_SPEED_FACTOR = ("minecraft:water", "minecraft:bubble_column")
INSIDE = ["kInsideNone", "kInsideWeb", "kInsideHoney", "kInsideCactus", "kInsideBerryBush", "kInsideBerries", "kInsidePowderSnow",
          "kInsideBubblesUp", "kInsideBubblesDown", "kInsideWitherRose", "kInsideTold",
          "kInsideCauldron", "kInsideLavaCauldron", "kInsideFire"]

# How an entity type moves. Everything is read off its class chain (gamedata/entities.json):
MOVERS = ["kMoverNone", "kMoverItem", "kMoverTnt", "kMoverLiving", "kMoverArmorStand", "kMoverFallingBlock", "kMoverOrb",
          "kMoverShot", "kMoverDragon", "kMoverCloud", "kMoverItemSpawner", "kMoverBolt", "kMoverBoat", "kMoverMinecart"]
# What flies and is moved here (phys::throwable_*, phys::arrow_*): the classes whose types are, and what each
# class of their chains declares of MOVE_METHODS, as of the version the port was written against - each read in
# the jar, and ported there. A chain that changes stops the generator. (The other projectiles - a fireball, a
# trident - stay where they are put until somebody ports them.)
#   getDefaultGravity: 0.03 of what is thrown, 0.05 of a potion and of an arrow, 0.07 of a bottle o' enchanting
#   getAirDrag: 0.99 of all of them
#   AbstractArrow.isPushedByFluid: not while it is in the ground - and then it has no base tick to look at a fluid
#   AbstractArrow.move, push: one in the ground falls when something else moves it, and is not pushed
SHOT_CLASSES = {"Arrow", "SpectralArrow", "Snowball", "ThrownEgg", "ThrownEnderpearl", "ShulkerBullet", "SmallFireball", "LargeFireball",
                "ThrownSplashPotion", "ThrownLingeringPotion", "ThrownExperienceBottle", "DragonFireball",
                "FireworkRocketEntity", "ThrownTrident", "WindCharge", "BreezeWindCharge", "EyeOfEnder", "FishingHook", "LlamaSpit",
                "WitherSkull", "IceBall"}
SHOT_DECLARES = {
    "AbstractArrow": {"getAirDrag", "getDefaultGravity", "isPushedByFluid", "move", "push"},
    "ThrowableProjectile": {"getAirDrag", "getDefaultGravity"},
    "AbstractThrownPotion": {"getDefaultGravity"},
    "ThrownExperienceBottle": {"getDefaultGravity"},
    # (Its tick is its own - it steers, and falls only when it is after nobody: server/mobs/mob_shulker.cpp.)
    "ShulkerBullet": {"getDefaultGravity", "getSoundSource"},
    # (Its fire goes out unheard - "playEntityOnFireExtinguishedSound() {}" - and its tick is its own: AbstractHurtingProjectile's,
    # phys::hurting_*.)
    "Fireball": {"playEntityOnFireExtinguishedSound"},
    # (Its ticks are their own as well: server/entities/wind_charges.cpp, fishing.cpp - which say what they make of these.)
    "AbstractWindCharge": {"makeBoundingBox", "push"},
    "FishingHook": {"getDefaultGravity"},
    # (Its tick is its own: server/mobs/mob_llama.cpp, tick_spit - whose kSpit and kSpitDrag say what these answer.)
    "LlamaSpit": {"getAirDrag", "getDefaultGravity"},
}
# The attributes a living entity's tick reads (LivingEntity.getAttributeValue in travel, move and what they
# call): src/phys takes them as values, of the entity's own instances. The methods that read them are among
# MOVE_METHODS below, so a class that answers one of them by itself - a squid's gravity - is seen.
PHYSICS_ATTRIBUTES = ("minecraft:gravity", "minecraft:step_height", "minecraft:friction_modifier", "minecraft:air_drag_modifier",
                      "minecraft:bounciness", "minecraft:water_movement_efficiency", "minecraft:movement_efficiency",
                      "minecraft:burning_time", "minecraft:explosion_knockback_resistance")

# Living classes that declare one of MOVE_METHODS, as of the version the port was written
# against. A class that appears here, disappears, or changes its set stops the generator: read
# it, then decide whether its types still move as plain LivingEntity.travel does.
MOVE_METHODS = ("travel", "getDefaultGravity", "maxUpStep", "move", "omnidirectionalAirMover", "pushEntities", "isPushable", "doPush",
                "push", "getAirDrag", "getEntityBounciness", "getBlockSpeedFactor", "onClimbable", "isEffectiveAi", "isImmobile",
                "makeBoundingBox", "jumpFromGround", "getJumpPower", "checkFallDamage", "getFlyingSpeed", "isAffectedByFluids",
                "igniteForTicks",
                # ...and in a fluid
                "isPushedByFluid", "travelInFluid", "travelInWater", "travelInLava", "getWaterSlowDown", "canStandOnFluid",
                "getFluidJumpThreshold", "getLiquidCollisionShape", "updateFluidInteraction", "jumpInLiquid",
                # ...and what is heard of it there
                "getSwimSplashSound", "getSwimHighSpeedSplashSound", "getSoundSource", "doWaterSplashEffect", "onEnterFluid",
                "shouldPlayLavaHurtSound", "playEntityOnFireExtinguishedSound")
LIVING_DECLARES = {
    "AbstractCubeMob": {"getSoundSource", "jumpFromGround", "push"}, "AbstractFish": {"travelInWater"},
    "AbstractHorse": {"isImmobile", "isPushable", "onClimbable"}, "AbstractNautilus": {"isPushedByFluid", "travelInWater"},
    "AgeableWaterCreature": {"isPushedByFluid"},
    "Allay": {"checkFallDamage", "travel"}, "ArmorStand": {"doPush", "isEffectiveAi", "isPushable", "pushEntities", "travel"},
    "Axolotl": {"getSwimSplashSound", "isPushedByFluid", "travelInWater"},
    "Bat": {"checkFallDamage", "doPush", "isPushable", "pushEntities"},
    "Bee": {"checkFallDamage", "jumpInLiquid", "omnidirectionalAirMover"}, "Breeze": {"getFluidJumpThreshold"},
    "Camel": {"travel"}, "Creaking": {"isPushable", "push"}, "Dolphin": {"getSwimSplashSound", "travelInWater"},
    "EnderDragon": {"getSoundSource"},
    "Drowned": {"isPushedByFluid", "travelInWater"}, "Fox": {"isImmobile"}, "Frog": {"isPushedByFluid", "travelInWater"},
    "Ghast": {"checkFallDamage", "getSoundSource", "onClimbable", "travel"}, "Guardian": {"travelInWater"},
    "HappyGhast": {"checkFallDamage", "getSoundSource", "onClimbable", "travel"}, "Hoglin": {"getSoundSource", "getSwimSplashSound"},
    "IronGolem": {"doPush"}, "Llama": {"isImmobile"}, "MagmaCube": {"jumpFromGround", "jumpInLiquid"},
    "Mannequin": {"isEffectiveAi", "isImmobile"},
    "Mob": {"isEffectiveAi", "jumpInLiquid"}, "Monster": {"getSoundSource", "getSwimSplashSound"},
    "Parrot": {"checkFallDamage", "doPush", "getSoundSource", "isPushable", "omnidirectionalAirMover"},
    "Phantom": {"checkFallDamage", "getSoundSource", "onClimbable", "travel"},
    "Player": {"onEnterFluid", "getBlockSpeedFactor", "getFlyingSpeed", "getSoundSource", "getSwimHighSpeedSplashSound",
               "getSwimSplashSound", "isAffectedByFluids", "isEffectiveAi", "isImmobile", "isPushedByFluid", "onClimbable", "travel"},
    "PolarBear": {"getWaterSlowDown"},
    "Rabbit": {"getJumpPower", "getSoundSource", "jumpFromGround"}, "Ravager": {"isImmobile"},
    "Shulker": {"getSoundSource", "makeBoundingBox", "move", "push"},
    "SkeletonHorse": {"getWaterSlowDown"},
    "Sniffer": {"jumpFromGround"}, "Spider": {"onClimbable"}, "Squid": {"getDefaultGravity", "travel"},
    "Strider": {"canStandOnFluid", "checkFallDamage", "getLiquidCollisionShape"},
    "SulfurCube": {"doPush", "getFluidJumpThreshold", "getSoundSource", "maxUpStep", "omnidirectionalAirMover", "travelInFluid"},
    "Turtle": {"isPushedByFluid", "travelInWater"}, "Warden": {"doPush", "isPushable"}, "WaterAnimal": {"isPushedByFluid"},
}
# What the classes that are moved here say of a fluid themselves (each read in the jar):
#   isPushedByFluid false: a current does not carry it
#   travelInWater: Axolotl, Frog, AbstractNautilus - moveRelative, move, and nine tenths of the velocity is left
#                  (kWaterGlide: no gravity, no fall)
#   getWaterSlowDown: what a tick in water leaves of its horizontal speed (0.8 in LivingEntity)
#   getFluidJumpThreshold: how deep "shallow" ends - 0.4, or nothing for what has its eyes lower; a breeze's eye height
#                  (EYE_HIGH_JUMP_THRESHOLD: phys::Kind::shallow_to_eyes)
# Drowned.isPushedByFluid and travelInWater ask whether it swims, and it swims only when its brain wants it to:
# LivingEntity's. jumpInLiquid (Mob, MagmaCube, Bee) is what a jump does in a fluid: phys::Kind::liquid_jump, lava_leap.
# Strider walks on lava - canStandOnFluid, a collision shape of lava that depends on who asks, and no fall while it is in it:
# LAVA_WALKERS.
# Sniffer.jumpFromGround: a jump like any other, and a push ahead of one that hardly moves and is on its way somewhere -
# of a sniffer's mind alone (phys::Steer::pushes_off, which server/mobs/mob_sniffer.cpp sets): no OWN_MOVEMENT.
# (docs/conventions/physics.md, "What swims": who has which, and what the game says of a body as it goes.)
NOT_PUSHED_BY_FLUID = {"Axolotl", "Frog", "AbstractNautilus", "AgeableWaterCreature", "WaterAnimal", "Turtle"}
#   travelInWater, of a class that glides: how hard it pushes on by its input ("moveRelative(x, input)": None is getSpeed()), and
#   what it then sinks by where nothing keeps it up ("if (getTarget() == null) setDeltaMovement(getDeltaMovement().add(0.0,
#   -0.005, 0.0))" and its like: phys::Body::keeps_up is the other answer). A drowned goes so only while it swims
#   (`kWaterSwims`: "isUnderWater() && wantsToSwim()"), and as LivingEntity does the rest of the time.
WATER_TRAVEL = {
    "Axolotl": ("kWaterGlide", None, 0.0), "Frog": ("kWaterGlide", None, 0.0), "AbstractNautilus": ("kWaterGlide", None, 0.0),
    "AbstractFish": ("kWaterGlide", 0.01, 0.005), "Dolphin": ("kWaterGlide", None, 0.005),
    "Guardian": ("kWaterGlide", 0.1, 0.005), "Turtle": ("kWaterGlide", 0.1, 0.005),
    "Drowned": ("kWaterSwims", 0.01, 0.0),
}
WATER_TRAVELS = ["kWaterDefault", "kWaterGlide", "kWaterSwims"]
# ...each held to the lines it was read from: moveRelative's first argument, and the last line that sets its velocity.
WATER_TRAVEL_LINES = {
    "Axolotl": ("this.getSpeed()", None), "Frog": ("this.getSpeed()", None), "AbstractNautilus": ("speed", None),
    "AbstractFish": ("0.01f", "-0.005d"), "Dolphin": ("this.getSpeed()", "-0.005d"), "Guardian": ("0.1f", "-0.005d"),
    "Turtle": ("0.1f", "-0.005d"), "Drowned": ("0.01f", None),
}
# Squid.travel: "move(MoverType.SELF, getDeltaMovement())" and no more - no input, no drag, no fall, in water or out of it: what
# becomes of its velocity is the tail of its aiStep (server/mobs, a squid's own).
DRIFTS = {"Squid"}
# What a mob's MoveControl adds to its velocity every tick, whatever the mob wants - before it travels
# (Mob.serverAiStep). Not a brain: it is how the mob sinks and floats. (up while it is in water, down while
# it is not on the ground):
#   SmoothSwimmingMoveControl with applyGravity - Frog, AbstractNautilus: 0.005 up in water
#   Drowned.DrownedMoveControl: 0.008 down off the ground, in the air too, for as long as it does not want to
#   swim (which takes a target, or the search for land: a brain)
# The recording shows them (physics_probe.py: fluid_frog_*, fluid_nautilus_pool, fluid_drowned_*).
MOVE_CONTROL = {"Frog": (0.005, 0.0), "AbstractNautilus": (0.005, 0.0), "Drowned": (0.0, -0.008), "Dolphin": (0.005, 0.0),
                "Tadpole": (0.005, 0.0)}
WATER_SLOW_DOWN = {"PolarBear": 0.98, "SkeletonHorse": 0.96}
# What is heard of it: the splash as it goes into water (getSwimSplashSound; the one at high speed is a player's
# alone, who has two: Game::splash), and among which sounds a client counts it (getSoundSource: SoundSource by
# ordinal - NEUTRAL, but what is hostile; an item is AMBIENT. What goes by more than its type - a rabbit is HOSTILE as the killer
# rabbit alone - is asked of its class: ClassHooks::sound_source, Game::sound_source).
SPLASHES = ["kSplashGeneric", "kSplashHostile", "kSplashAxolotl",     # entity.generic.splash, entity.hostile.splash, entity.axolotl.splash
            "kSplashPlayer", "kSplashDolphin"]                        # entity.player.splash, entity.player.splash.high_speed; entity.dolphin.splash
SPLASH = {"Monster": "kSplashHostile", "Hoglin": "kSplashHostile", "Axolotl": "kSplashAxolotl", "Player": "kSplashPlayer", "Dolphin": "kSplashDolphin"}
SOUND_SOURCE = {"Monster": 5, "Hoglin": 5, "EnderDragon": 5, "AbstractCubeMob": 5, "SulfurCube": 6, "Shulker": 5, "ShulkerBullet": 5, "ItemEntity": 8, "ExperienceOrb": 8, "Player": 7,
                "Ghast": 5, "Phantom": 5, "HappyGhast": 6, "Parrot": 6}
SOUND_AS_ENTITY = {"Rabbit"}
EYE_HIGH_JUMP_THRESHOLD = {"Breeze"}
# jumpInLiquid: Mob's is phys::jump's own (whether its navigation may float), a bee's is FLIES' `liquid_jump`, a magma cube's its
# class's to say (in lava its velocity up is 0.22 and a twentieth of its size, whatever it was: phys::Kind::lava_leap).
LIQUID_JUMPERS = {"Mob", "Bee", "MagmaCube"}
# Classes that move in a way of their own - by one of the methods above, or by writing their
# velocity in tick / aiStep / customServerAiStep (AbstractFish and Dolphin flop).
# Their types are left where they are put, as before there was physics - **until they think**: a type is moved from the day every
# class of it is entered in gen_mobs.PORTED_MOBS, and what they do to its body has its row in the tables of this file by then.
# (What flies is FLIES, below: likewise.) The EnderDragon has a mover of its own, kMoverDragon: its aiStep is not LivingEntity's at all
# (server/end/dragon.cpp, phys/dragon.hpp).
# (Creaking.isPushable and push, "only while canMove()": Game::creaking_frozen, which Game::push and push_entities ask - it is ported
# with its mind, server/mobs/mob_creaking.cpp, and moves as LivingEntity does.)
OWN_MOVEMENT = {"Mannequin", "Squid", "SulfurCube", "AbstractFish", "Dolphin", "EnderDragon", "Guardian", "Turtle", "Player"}
# ...and the ones whose way is ported and written down here (docs/conventions/physics.md, "What flies"), which are moved as soon as
# they think: a type is where it was put until its class is entered in gen_mobs.PORTED_MOBS (or in a family's CLASSES), and from
# then on it is a kMoverLiving with this row of gen::physics::kFlight - nothing here changes with its mind. Each says what its
# class declares of FLIGHT_METHODS, by the digest of the lines `mcgen.py pseudo` prints of it, and what the port makes of it:
#   travel     "flies": "travelFlying(input, <speed>)", `speed` that number; "at_its_speed": "travelFlying(input, getSpeed())";
#              "by_attribute": travelFlying with FLYING_SPEED * 5 / 3 in all three; none: LivingEntity.travel, all of it
#   all_ways   omnidirectionalAirMover answers true: the air slows it up and down as it does sideways (0.91, not 0.98)
#   flaps      isFlapping: "by_way" (flyDist > nextFlap), "aloft" (!onGround()), "aloft_by_time", "by_time" - in one tick of
#              `every` (a phantom's count is ahead of its ticks by its id times `ahead`)
#   grips      LivingEntity.onClimbable is its own: false of what declares one that answers false
#   liquid_jump  jumpInLiquid adds this       tick_keeps  Bat.tick: what is left of getDeltaMovement().y behind the rest, and that it
#              hangs (phys::Body::hangs)       passes_walls  Vex.tick: noPhysics for the length of super.tick()
#   never_held makeStuckInBlock is empty       acts_first  WitherBoss.aiStep moves it before super.aiStep(): Game::acts_first
#   pushed     isPushable answers false        pushes      doPush, pushEntities: "nobody", "no_player" - "nothing": it goes through
#              all there is while it ticks (Entity.push asks noPhysics of both), and is crammed all the same
FLIES = {
    "Allay": {"methods": {"travel": "c0a6a4240657", "isFlapping": "e02262f32068"}, "travel": "at_its_speed", "flaps": "aloft"},
    "Bat": {"methods": {"isFlapping": "c96bdd84f4b7", "isPushable": "6be2e46a3d07", "doPush": "e3b0c44298fc", "pushEntities": "e3b0c44298fc", "tick": "caf1bd91d175"},
            "flaps": "by_time", "every": 10, "tick_keeps": 0.6, "pushed": False, "pushes": "nobody"},
    "Bee": {"methods": {"isFlapping": "5b0d7adcdca6", "isFlying": "e02262f32068", "omnidirectionalAirMover": "f58b7c3af621", "jumpInLiquid": "c8b0c173d369"},
            "all_ways": True, "flaps": "aloft_by_time", "every": 2, "liquid_jump": 0.01},
    "Ghast": {"methods": {"travel": "5400bfbaaaca", "onClimbable": "6be2e46a3d07"}, "travel": "flies", "speed": 0.02, "grips": False},
    "HappyGhast": {"methods": {"travel": "793b0454463a", "onClimbable": "6be2e46a3d07"}, "travel": "by_attribute", "grips": False},
    # (Its fall is a chicken's, behind LivingEntity's aiStep: FALL_KEPT.)
    "Parrot": {"methods": {"isFlapping": "79e620bffeff", "onFlap": "06e2bb37fff4", "isPushable": "f58b7c3af621", "doPush": "4fd3a3588053", "omnidirectionalAirMover": "f58b7c3af621",
                           "calculateFlapping": "325f9ace4569", "isFlying": "e02262f32068"},
               "all_ways": True, "flaps": "by_way", "pushes": "no_player"},
    "Phantom": {"methods": {"travel": "92a980b80cec", "onClimbable": "6be2e46a3d07", "isFlapping": "ede9fe5f1d33", "getUniqueFlapTickOffset": "be5c56721bed"},
                "travel": "flies", "speed": 0.2, "grips": False, "flaps": "by_time", "every": 25, "ahead": 3},
    # (Of its tick the first line, "noPhysics = true", and of the two behind super's "noPhysics = false" alone: the other,
    # "setNoGravity(true)", is its mind's - docs/conventions/physics.md, "What flies" -, as what follows them is: its life runs out.)
    "Vex": {"methods": {"isFlapping": "728a7d3ba5a2", "isAffectedByBlocks": "51e057d39ba2", "tick": "c8645b7a1c42"},
            "flaps": "by_time", "every": 4, "passes_walls": True, "pushes": "nothing"},
    # (Who ports its mind: it answers a portal itself too - gen.CAN_USE_PORTAL.)
    "WitherBoss": {"methods": {"makeStuckInBlock": "e3b0c44298fc", "aiStep": "16d635af5d30"}, "never_held": True, "acts_first": True},
}
FLIGHT_METHODS = ("travel", "omnidirectionalAirMover", "isFlapping", "onFlap", "isPushable", "doPush", "pushEntities", "jumpInLiquid",
                  "onClimbable", "makeStuckInBlock", "isAffectedByBlocks", "isFlying", "getFlyingSpeed", "travelFlying")
# ...and what they rest on, LivingEntity's.
FLIGHT_OF_LIVING = {"travelFlying": "c8c9cdaf48ef", "travelInAir": "78efe349c281", "getFlyingSpeed": "ec3298e3993d"}
AIR_TRAVELS = ["living", "flies", "at_its_speed", "by_attribute"]
FLAPS = ["never", "by_way", "aloft", "aloft_by_time", "by_time"]
PUSHES = ["everybody", "no_player", "nothing", "nobody"]
# ...and the one that climbs what it runs into, which is ported with its mind (gen_mobs.PORTED_MOBS: Spider).
# Spider.onClimbable answers by a flag of its own - "setClimbing(horizontalCollision)" at the end of its tick - where
# LivingEntity's asks the block it is in; and its makeStuckInBlock lets a cobweb be. phys::Body::climbs is that
# flag, the game's to set (Game::spider_climbs); what LivingEntity.travel does of it is ported (handleOnClimbable,
# and the 0.2 up at what it runs into), and recorded: a spider's walks up a wall (mob_probe.py walks()).
WALL_CLIMBERS = {"Spider"}
# ...and whom powder snow does not hold, by the digest of its makeStuckInBlock ("if (!state.is(Blocks.POWDER_SNOW))
# super.makeStuckInBlock(...)"): it is not slowed by it, and its fall is not broken there. phys::Kind::free_in_snow.
FREE_IN_SNOW = {"Frostbite": "fc59a4d00ca3"}
# ...and the one whose way is a line of its aiStep behind LivingEntity's, which is ported with it: what a tick
# leaves of a fall. Chicken.aiStep: "if (!onGround() && movement.y < 0.0) setDeltaMovement(movement.multiply(1.0,
# 0.6, 1.0))" - the class is entered in gen_mobs.PORTED_MOBS (its aiStep: "ported"), and the fall is recorded: a
# chicken's walks off a drop and down stairs (mob_probe.py walks() -> tests/unit/data/walks.bin), and its fall tick
# by tick on both servers (mob_probe.py, the part `farm`).
# (Parrot.calculateFlapping, which its aiStep ends with, does the same to a parrot's fall: FLIES.)
FALL_KEPT = {"Chicken": 0.6, "Parrot": 0.6}
# ...and the one whose line is at the head of its aiStep, before LivingEntity's - which it is ported with
# (gen_mobs.PORTED_MOBS: Blaze). Blaze.aiStep: "if (!onGround() && getDeltaMovement().y < 0.0)
# setDeltaMovement(getDeltaMovement().multiply(1.0, 0.6, 1.0))", then super.aiStep(): the fall the last tick left, as
# the base tick left it, is cut before the velocity under 0.003 is dropped and before it thinks (a blaze rises
# towards whom it is after: Game::blaze_step). Its fall is compared tick by tick (mob_probe.py, the part `fight`).
FALL_KEPT_FIRST = {"Blaze": 0.6}
# ...and the one that has no way at all, which is ported with its mind (gen_mobs.PORTED_MOBS: Shulker): its
# getDeltaMovement answers Vec3.ZERO and its setDeltaMovement does nothing, so whatever would move it - its travel, a
# blow, a current, a fall - moves it nowhere; its setPos puts it in the middle of a block; its makeBoundingBox is by
# how far it is open (Game::box_of) and its push does nothing (nobody pushes it). It stays where it is, as a mob whose
# tag says NoAI does (phys::living_stay), and thinks.
NEVER_MOVES = {"Shulker"}
# ...and the one to whom lava is a floor, which is ported with its mind (gen_mobs.PORTED_MOBS: Strider): a source of lava with no
# lava over it is half a block high to one that is above that (LiquidBlock.getCollisionShape asks "getLiquidCollisionShape()",
# Block.column(16.0, 0.0, 8.0), and "canStandOnFluid(fluid)": fluid.is(FluidTags.LAVA) - world::Who::lava), where the cell it
# stands in holds lava it travels as in the air (LivingEntity.shouldTravelInFluid), and in lava it does not fall
# (Strider.checkFallDamage: "if (isInLava()) resetFallDistance(); else super.checkFallDamage(...)"). phys::Kind::lava_walker. What
# keeps it up in lava that is deeper is the tail of its tick (Strider.floatStrider: server/mobs/mob_strider.cpp). Its walks on
# lava and off it are compared tick by tick (mob_probe.py -k walk -k strider, mount_probe.py -k lava).
LAVA_WALKERS = {"Strider"}
# ...and the one whose class says of its body itself what no row does, behind phys::resize (ClassHooks::body: SulfurCubeCode::body): what
# is shallow to it (a fifth of its height), and that a fluid bears it while the block in it floats (travelInFluid: phys::Kind::buoyant, bobs).
SAID_OF_ITS_BODY = {"SulfurCube"}
# Which classes have a word above for which of the fluid's methods: a class answers for the methods it is entered with, and for no
# other that it declares (a dolphin was entered for its travelInWater, and its splash was nobody's).
FLUID_WORDS = {
    "isPushedByFluid": NOT_PUSHED_BY_FLUID | {"Drowned"},       # (while it swims, by kWaterSwims)
    "travelInFluid": SAID_OF_ITS_BODY,
    "travelInWater": set(WATER_TRAVEL), "getWaterSlowDown": set(WATER_SLOW_DOWN), "getFluidJumpThreshold": EYE_HIGH_JUMP_THRESHOLD | SAID_OF_ITS_BODY,
    "canStandOnFluid": LAVA_WALKERS, "getLiquidCollisionShape": LAVA_WALKERS, "jumpInLiquid": LIQUID_JUMPERS,
    "getSwimSplashSound": set(SPLASH), "getSoundSource": set(SOUND_SOURCE) | SOUND_AS_ENTITY,
}
# ...and the one whose own way is a line at the head of its travel, which is ported with its mind (gen_mobs.PORTED_MOBS:
# Camel). Camel.travel: "if (refuseToMove() && onGround()) { setDeltaMovement(getDeltaMovement().multiply(0.0, 1.0, 0.0));
# input = input.multiply(0.0, 1.0, 0.0); } super.travel(input)" - one that sits, or is on its way down or up, goes
# nowhere. phys::Body::holds_still is refuseToMove(), the game's to set (Game::camel_holds_still); the size it has while it
# sits is its pose's (Game::size_of). A camel husk is a Camel that says nothing of its body itself, but that it is never a
# young one (canBeABaby): it moves as one. A camel's walks are in mob_probe.py walks(); how both fall
# and are pushed, in its part `camel`.
# LivingEntity.isPushable asks whether its chunk ticks, whether it lives, and whether it is on a ladder. AbstractHorse's is
# "!isVehicle()" alone and a parrot's `true`: none of the three is asked of those, so a horse is pushed where nothing ticks.
# (The others that have their own, Bat, ArmorStand, Creaking and Warden, are never pushed or ask more than LivingEntity's:
# none of them is moved here.)
PUSHED_ANYHOW = {"AbstractHorse", "Parrot"}
# Entity.getMoveSimulationType(): the classes that declare it, and those of them that answer
# SERVER_AND_CLIENT - what a client moves by itself between the server's updates. (The dragon
# does while it dies; a player answers AUTHORITATIVE_SIDE_AND_SERVER.)
SIMULATION_DECLARES = {"Entity", "EnderDragon", "ExperienceOrb", "FallingBlockEntity", "ItemEntity", "Player", "PrimedTnt", "Projectile"}
CLIENT_SIMULATED = {"ExperienceOrb", "FallingBlockEntity", "ItemEntity", "PrimedTnt", "Projectile"}


def cdouble(v: float) -> str:
    s = repr(float(v))
    return s if ("." in s or "e" in s or "inf" in s) else s + ".0"


def simulation_declarations(version: str) -> set[str]:
    """The entity classes (short names) that declare getMoveSimulationType (javap -p)."""
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        names = [n[:-6].replace("/", ".") for n in z.namelist()
                 if n.startswith("net/minecraft/world/entity/") and n.endswith(".class") and b"getMoveSimulationType" in z.read(n)]
    out, current = set(), None
    for line in mcgen.javap_text(version, ["-p"], sorted(names)).splitlines():
        m = re.match(r"^(?:public |protected |private |abstract |final |static )*(?:class|interface|enum) ([\w.$]+)", line)
        if m:
            current = m.group(1).rsplit(".", 1)[1]
        elif current and re.search(r"\bgetMoveSimulationType\(", line):
            out.add(current)
    return out


def check_water_travel(version: str) -> None:
    """WATER_TRAVEL against each class's travelInWater, as `pseudo` prints it."""
    if set(WATER_TRAVEL) != set(WATER_TRAVEL_LINES) or {c for c, m in LIVING_DECLARES.items() if "travelInWater" in m} != set(WATER_TRAVEL):
        die("gen_physics.WATER_TRAVEL is not the classes that declare travelInWater")
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        named = [n[:-6].replace("/", ".") for n in z.namelist() if n.startswith("net/minecraft/world/entity/") and n.endswith(".class")]
    for short, (push, sink) in WATER_TRAVEL_LINES.items():
        full = next(n for n in named if n.rsplit(".", 1)[1] == short)
        text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [full]), None, fields=False)
        body = re.search(r"^  protected void travelInWater\(.*?^  }$", text, re.M | re.S).group(0)
        lines = [f"this.moveRelative({push}, input);", "this.setDeltaMovement(this.getDeltaMovement().scale(0.9d));"]
        sinks = re.findall(r"addDeltaMovement\(0, (\S+), 0\)", body)
        if any(line not in body for line in lines) or sinks != ([sink] if sink else []):
            die(f"{full}.travelInWater reads\n{body}\n       gen_physics.WATER_TRAVEL was written against another: read it, then change both tables")


def living_declarations(version: str, classes: set[str]) -> dict[str, set[str]]:
    """{class: the MOVE_METHODS it declares itself}, for entity classes by short name (javap -p)."""
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        names = [n[:-6].replace("/", ".") for n in z.namelist() if n.startswith("net/minecraft/world/entity/") and n.endswith(".class")]
    full = {}
    for short in classes:
        found = [n for n in names if n.rsplit(".", 1)[1] == short]
        if len(found) != 1:
            die(f"entity class {short}: {len(found)} classes of that name in the jar")
        full[found[0]] = short
    out: dict[str, set[str]] = {}
    current = None
    for line in mcgen.javap_text(version, ["-p"], sorted(full)).splitlines():
        m = re.match(r"^(?:public |protected |private |abstract |final |static )*(?:class|interface|enum) ([\w.$]+)", line)
        if m:
            current = full.get(m.group(1))
        elif current:
            for method in MOVE_METHODS:
                if re.search(r"\b" + method + r"\(", line):
                    out.setdefault(current, set()).add(method)
    return out


def check_flight(version: str) -> None:
    """FLIES, held to the bytecode: which of FLIGHT_METHODS each class declares, and how each method that is entered reads."""
    import gen_steps    # (which has the reader of whole methods)
    wrong = []
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        names = {n[:-6].replace("/", ".").rsplit(".", 1)[1]: n[:-6].replace("/", ".") for n in z.namelist()
                 if n.startswith("net/minecraft/world/entity/") and n.endswith(".class")}
    for cls, methods in ({c: row["methods"] for c, row in FLIES.items()} | {"LivingEntity": FLIGHT_OF_LIVING}
                         | {c: {"makeStuckInBlock": digest} for c, digest in FREE_IN_SNOW.items()}).items():
        bodies = gen_steps._bodies(version, names[cls])
        if cls in FLIES and (strangers := {m for m in FLIGHT_METHODS if m in bodies} - set(methods)):
            wrong.append(f"{cls} declares {sorted(strangers)}, which its entry does not name")
        for method, digest in methods.items():
            if method not in bodies:
                wrong.append(f"{cls} declares no {method}")
            elif (now := gen_steps._digest(bodies[method])) != digest:
                wrong.append(f"{cls}.{method} is {now}, entered as {digest or 'nothing'}")
        if cls in FLIES and "every" in FLIES[cls]:
            text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [names[cls]]), None, fields=True)
            count = re.search(r"TICKS_PER_FLAP = (?:Mth\.ceil\()?([\d.]+)f", text)
            if not count or math.ceil(float(count.group(1))) != FLIES[cls]["every"]:
                wrong.append(f"{cls}.TICKS_PER_FLAP is {count.group(1) if count else None}, entered as {FLIES[cls]['every']}")
    if wrong:
        die("gen_physics.FLIES: what flies does not read as it was read (mcgen.py pseudo; then the table, and src/phys):\n       " +
            "\n       ".join(wrong))


def flight_of(chain: list[str]) -> dict:
    return next((FLIES[c] for c in chain if c in FLIES), {})


def emit(hdr: str, version: str, ext_blocks: list, st: dict, shapes: list, grids: list, game: dict, tagged, placeable: set[str],
         entity_ids: dict[str, int], cfloat32, report: dict) -> dict:
    """`st`: blockdata's per-state columns; `shapes`: its collision shapes (lists of boxes), `grids`:
    the same shapes as grids (x, y, z: coordinates; cells: '0' / '1' in BitSetDiscreteVoxelShape's order);
    `tagged(name)`: the block ids of a block tag; `placeable`: names of the blocks that can be placed."""
    n = len(st["block"])
    large_col = game["states"]["columns"]["large_collision_shape"]
    full_col = game["states"]["columns"]["collision_full_block"]

    # ---- shapes
    if len(grids) != len(shapes):
        die("blockdata.json has no grid for every collision shape - run: mcgen.py blockdata")
    kinds = []          # per shape id: 0 none, 1 cube, 2 box (one cell, not the whole block), 3 grid
    records = []        # (coords offset, cells offset, nx, ny, nz)
    all_coords: list[float] = []
    all_cells: list[int] = []
    for sid, (boxes, grid) in enumerate(zip(shapes, grids)):
        coords = [grid["x"], grid["y"], grid["z"]]
        size = [len(c) - 1 for c in coords]
        if not boxes:
            if any(coords) or grid["cells"]:
                die(f"collision shape {sid}: no boxes, and a grid")
            kinds.append(0)
            records.append((0, 0, 0, 0, 0))
            continue
        if min(size) < 1 or len(grid["cells"]) != size[0] * size[1] * size[2] or any(c != sorted(c) for c in coords):
            die(f"collision shape {sid}: its grid is not one")
        cells = {(x, y, z) for x in range(size[0]) for y in range(size[1]) for z in range(size[2])
                 if grid["cells"][(x * size[1] + y) * size[2] + z] == "1"}   # BitSetDiscreteVoxelShape.getIndex
        # The grid and the boxes are two views of one shape: every box is whole cells, every full cell is in a box.
        covered = set()
        for b in boxes:
            if any(b[a] not in coords[a] or b[a + 3] not in coords[a] for a in range(3)):
                die(f"collision shape {sid}: a box that does not end on its grid's lines")
            r = [range(coords[a].index(b[a]), coords[a].index(b[a + 3])) for a in range(3)]
            covered |= {(x, y, z) for x in r[0] for y in r[1] for z in r[2]}
        if covered != cells:
            die(f"collision shape {sid}: its boxes and its cells are not the same space")
        one_cell = size == [1, 1, 1]
        kinds.append(1 if one_cell and coords == [[0.0, 1.0]] * 3 else 2 if one_cell else 3)
        if max(size) > 255 or len(all_coords) > 0xFFFF or len(all_cells) > 0xFFFF:
            die(f"collision shape {sid}: does not fit the Shape record")
        bits = 0
        for x, y, z in cells:
            bits |= 1 << ((x * size[1] + y) * size[2] + z)
        words = [(bits >> (64 * i)) & 0xFFFFFFFFFFFFFFFF for i in range((size[0] * size[1] * size[2] + 63) // 64)]
        records.append((len(all_coords), len(all_cells), *size))
        all_coords += coords[0] + coords[1] + coords[2]
        all_cells += words
    if shapes[0] != [] or kinds[1] != 1:
        die("collision shapes 0 and 1 are not the empty one and the full block")

    # ---- materials
    block_names = [b["name"] for b in ext_blocks]
    flag = {name: value for name, value, _ in MATERIAL_FLAGS}
    materials: list[tuple] = []
    material_of: list[int] = []
    for bid, name in enumerate(block_names):
        gb = game["blocks"][name]
        s = gb["settings"]
        f = 0
        f |= flag["kOwnSpeedFactor"] if name in OWN_SPEED_FACTOR else 0
        f |= flag["kAskedShape"] if gb["hooks"].get("getCollisionShape") == "ScaffoldingBlock" else 0
        f |= flag["kMovingShape"] if gb["class"][0] in MOVING_SHAPE else 0
        # Entity.checkInsideBlocks takes an entity for inside a block when it meets the shape the
        # block has for that - the whole cell, but for a few classes. The port asks none: it
        # tells every block the entity's box passes, and the fluid in it. That is the same thing
        # as long as no block with another shape holds a fluid.
        if "getEntityInsideCollisionShape" in gb["hooks"] and ("LiquidBlockContainer" in gb["interfaces"] or "LiquidBlock" in gb["class"]):
            die(f"{name}: holds a fluid, and {gb['hooks']['getEntityInsideCollisionShape']}.getEntityInsideCollisionShape is not "
                "the whole block: phys::check_inside_leg does not ask")
        inside = HURTS_INSIDE.get(gb["hooks"].get("entityInside")) or TOLD_INSIDE.get(gb["hooks"].get("entityInside"), "kInsideNone")
        fall = "kFallPlain"
        if "fallOn" in gb["hooks"]:
            if gb["hooks"]["fallOn"] not in FALL_ON:
                die(f"{name}: {gb['hooks']['fallOn']}.fallOn - read it, then gen_physics.FALL_ON")
            fall = FALL_ON[gb["hooks"]["fallOn"]]
        if "stepOn" in gb["hooks"]:
            if gb["hooks"]["stepOn"] in STEP_ON:
                f |= flag[STEP_ON[gb["hooks"]["stepOn"]]]
            else:
                die(f"{name}: {gb['hooks']['stepOn']}.stepOn - read it, then gen_physics.STEP_ON")
        if "getFallDistanceReduction" in gb["hooks"]:
            die(f"{name}: {gb['hooks']['getFallDistanceReduction']}.getFallDistanceReduction computes: gen_physics takes the setting")
        if name in placeable:
            for hook in ENTITY_HOOKS:
                if hook not in gb["hooks"]:
                    continue
                key = (hook, gb["hooks"][hook])
                if key not in PORTED_ENTITY_HOOKS:
                    die(f"{name}: a placeable block whose {key[1]}.{hook} is not ported (gen_physics.PORTED_ENTITY_HOOKS)")
                what = PORTED_ENTITY_HOOKS[key]
                if what in INSIDE:
                    inside = what
                elif what in flag:
                    f |= flag[what]
            moved = moves_its_shape(gb["hooks"])
            asked = gb["hooks"].get("getCollisionShape") in ASKED_COLLISION_SHAPE or gb["class"][0] in MOVING_SHAPE
            if "getCollisionShape" in gb["hooks"] and gb["hooks"]["getCollisionShape"] not in CONSTANT_COLLISION_SHAPE and not moved and not asked:
                die(f"{name}: a placeable block whose collision shape {gb['hooks']['getCollisionShape']} computes")
            if s["dynamicShape"] and not moved and not asked:
                die(f"{name}: a placeable block with a dynamic shape")
        m = (s["friction"], s["speedFactor"], s["jumpFactor"], s["bounceRestitution"], f, inside, fall, s["fallDistanceReduction"])
        if m not in materials:
            materials.append(m)
        material_of.append(materials.index(m))
    default = (0.6, 1.0, 1.0, 0.0, 0, "kInsideNone", "kFallPlain", 0.0)
    if default not in materials:
        die("no block has the default material")
    # A state that is another thing to an entity than its block is: the tip of a stalagmite
    # (PointedDripstoneBlock.fallOn asks TIP_DIRECTION and THICKNESS), a berry bush that has grown
    # (SweetBerryBushBlock.entityInside: AGE).
    state_material: dict[int, int] = {}

    def override(block: str, properties: dict, change) -> None:
        bid = block_names.index(block)
        made = change(materials[material_of[bid]])
        if made not in materials:
            materials.append(made)
        hit = [sx["id"] for sx in report[block]["states"] if all(sx.get("properties", {}).get(k) in v for k, v in properties.items())]
        if not hit:
            die(f"{block}: no state with {properties}")
        for sid in hit:
            state_material[sid] = materials.index(made)
    for speleothem in ("minecraft:pointed_dripstone", "minecraft:icicle"):      # SpeleothemBlock.fallOnDamage
        override(speleothem, {"vertical_direction": ("up",), "thickness": ("tip",)}, lambda m: m[:6] + ("kFallStalagmite", m[7]))
    override("minecraft:sweet_berry_bush", {"age": ("1", "2", "3")}, lambda m: m[:5] + ("kInsideBerries",) + m[6:])
    override("minecraft:bubble_column", {"drag": ("true",)}, lambda m: m[:5] + ("kInsideBubblesDown",) + m[6:])
    # Air's material first: the entity code asks for the material of the block under an entity
    # in the air more often than for any other.
    order = sorted(range(len(materials)), key=lambda i: (materials[i] != default, i))
    rank = {old: new for new, old in enumerate(order)}
    if len(materials) > 32:
        die(f"{len(materials)} block materials: kState has five bits for them")

    # ---- kState
    state = bytearray(n)
    moved_blocks = {b for b in block_names if moves_its_shape(game["blocks"][b]["hooks"])}
    moved_boxes: list = []
    moved_states: list = []
    for i in range(n):
        sid = st["collision_shape"][i]
        kind = 0 if sid < 0 else kinds[sid]
        bid = st["block"][i]
        name = block_names[bid]
        is_large = sid >= 0 and any(c < 0.0 or c > 1.0 for b in shapes[sid] for c in b)
        # (A block with a dynamic shape has no cache, and "cache == null || cache.largeCollisionShape": it counts
        # as one that reaches out, whatever its shape - the cells on the faces of a query are read for it.)
        if game["blocks"][name]["hooks"].get("getCollisionShape") in ASKED_COLLISION_SHAPE or game["blocks"][name]["class"][0] in MOVING_SHAPE:
            is_large = bool(large_col[i])
        if sid >= 0 and bool(large_col[i]) != is_large:
            die(f"state {i} ({name}): hasLargeCollisionShape disagrees between gamedata and the boxes")
        # Entity.moveTowardsClosestSpace asks isCollisionShapeFullBlock: that is kShapeCube.
        if sid >= 0 and bool(full_col[i]) != (kind == 1):
            die(f"state {i} ({name}): isCollisionShapeFullBlock is not 'its collision shape is the full block'")
        if name in moved_blocks:
            # Its shape is one box - the state's - moved by where the block stands and never out of the block: a
            # box to the collision query, which finds it by having no shape in the table (kMovedBoxes).
            # (The icicle's shape is said to be dynamic as every speleothem's, and nothing moves it: an offset of nothing.)
            off = game["blocks"][name].get("offset") or {"type": "XZ", "max_horizontal": 0.0}
            box = game["states"]["shapes"][game["states"]["columns"]["collision_shape"][i]]
            if sid >= 0 or len(box) != 1 or off["type"] != "XZ" or any(
                    c - off["max_horizontal"] < 0.0 or c + off["max_horizontal"] > 1.0 for c in (box[0][0], box[0][2], box[0][3], box[0][5])):
                die(f"{name}: gen_physics.MOVED_COLLISION_SHAPE - its collision shape is not one box, moved sideways within its block")
            if box[0] not in moved_boxes:
                moved_boxes.append(box[0])
            moved_states.append((i, moved_boxes.index(box[0])))
            kind = 2
        elif name in placeable:
            # (Powder snow's does: kShapeNone here, and what it is to somebody is world::Who's to say.)
            if sid < 0 and game["blocks"][name]["hooks"].get("getCollisionShape") not in ASKED_COLLISION_SHAPE:
                die(f"{name}: a placeable block whose collision shape depends on who asks")
        state[i] = kind | (4 if is_large else 0) | rank[state_material.get(i, material_of[bid])] << 3
    if not moved_boxes or len(moved_boxes) > 255:
        die("gen_physics.MOVED_COLLISION_SHAPE: no such block, or more boxes than a byte counts")
    # ---- kTagged
    tags = gen_tags.tags
    by_state = {"block": st["block"]}
    of_state = [game["blocks"][block_names[b]] for b in st["block"]]
    tags.table("physics::kTagged", n, of="state")
    tagged_states = [0] * n
    for bit, (name, tag, _) in enumerate(TAG_FLAGS):
        gates = [(None, None, [1 << bit if "FenceGateBlock" in b["class"] else None for b in of_state])] if name == "kWallOrGate" else []
        for i, v in enumerate(tags.column("physics::kTagged", 1 << bit, [*gates, ("block", tag, 1 << bit), (None, None, 0)], by_state)):
            tagged_states[i] |= v
    # BlockState.isSuffocating, a bit a state (gamedata: asked of every state). Of a block that says nothing of its own it is
    # "state.is(BlockTags.CAUSES_SUFFOCATION) && state.isCollisionShapeFullBlock(level, pos)" (BlockBehaviour.Properties).
    choking = game["states"]["columns"]["suffocating"]
    if len(choking) != n:
        die("gamedata/states.json: `suffocating` is not a column of every state - run: mcgen.py gamedata")
    full = [bool(v) for v in game["states"]["columns"]["collision_full_block"]]
    own = [any(c in OWN_SUFFOCATING for c in (b["class"][0], b["name"].split(":", 1)[1], b["name"].rsplit("_", 1)[-1])) for b in of_state]
    tags.table("physics::kSuffocating", n, of="state", width=0)
    now = tags.column("physics::kSuffocating", 1, [(None, None, [int(bool(choking[s])) if own[s] else None if full[s] else 0 for s in range(n)]),
                                                   ("block", "causes_suffocation", 1), (None, None, 0)], by_state)
    if odd := sorted({of_state[s]["name"] for s in range(n) if now[s] != bool(choking[s])}):
        die(f"{', '.join(odd)}: isSuffocating is not a whole block's of #causes_suffocation - Blocks gives it one of its own: gen_physics.OWN_SUFFOCATING")
    choking_words = [sum(1 << b for b in range(64) if w * 64 + b < n and choking[w * 64 + b]) for w in range((n + 63) // 64)]

    o = [hdr, """
#include "entities.hpp"
#include "tag_sets.hpp"

// What entity physics reads off a block state and an entity type (tools/mcgen/gen_physics.py).
namespace proto::gen::physics {

// ---- kState[state]: one byte, the first thing a collision query loads for a block.
inline constexpr unsigned char kShapeMask = 0x3;   // the kind of its collision shape:
inline constexpr unsigned char kShapeNone = 0;     //   none (or one that depends on who asks: scaffolding, powder snow)
inline constexpr unsigned char kShapeCube = 1;     //   the full block (Shapes.block())
inline constexpr unsigned char kShapeBox = 2;      //   one box off the 1/8 grid: a shape of one cell (a chest, honey)
inline constexpr unsigned char kShapeGrid = 3;     //   cells: kShapes[state::collision_of(state)]
inline constexpr unsigned char kLarge = 0x4;       // BlockState.hasLargeCollisionShape(): reaches out of its block
inline constexpr unsigned kMaterialShift = 3;      // kMaterials[kState[state] >> 3]
// The collision shape of a state that is a kShapeBox and has none in the table (state::kDynamicCollision): a box
// (x0 x1 y0 y1 z0 z1), moved by where the block stands (BlockState.getOffset: bamboo, a speleothem). kMovedStates:
// those states, ascending; kMovedBoxOf: the box of each.
inline constexpr double kMovedBoxes[MOVED_COUNT][6] = {MOVED_BOXES};
inline constexpr unsigned short kMovedStates[MOVED_STATE_COUNT] = {MOVED_STATES};
inline constexpr unsigned char kMovedBoxOf[MOVED_STATE_COUNT] = {MOVED_BOX_OF};
inline constexpr unsigned char kState[] = {
#embed "state_physics.bin"
};

// ---- what a block is to an entity in or on it
struct Material {
    float friction;         // Block.getFriction()
    float speed_factor;     // Block.getSpeedFactor()
    float jump_factor;      // Block.getJumpFactor()
    float bounce;           // Block.getBounceRestitution()
    unsigned short flags;
    unsigned char inside;   // kInside*: BlockBehaviour.entityInside
    unsigned char fall;     // kFall*: Block.fallOn, of what lands on it
    float fall_reduction;   // Block.getFallDistanceReduction(): how much of a fall onto it does not count (a bed)
};
""".replace("MOVED_COUNT", str(len(moved_boxes)))
         .replace("MOVED_BOXES", ", ".join("{" + ", ".join(repr(float(b[k])) for k in (0, 3, 1, 4, 2, 5)) + "}" for b in moved_boxes))
         .replace("MOVED_STATE_COUNT", str(len(moved_states)))
         .replace("MOVED_STATES", ", ".join(str(i) for i, _ in moved_states))
         .replace("MOVED_BOX_OF", ", ".join(str(b) for _, b in moved_states))]
    o.append("// Block.fallOn: Block's (the fall, less what the block takes off it), a fifth of it (hay; honey), none\n"
             "// (slime), a stalagmite's tip (two and a half blocks more, twice over), a sound and no more (powder snow)\n")
    for i, name in enumerate(FALLS):
        o.append(f"inline constexpr unsigned char {name} = {i};\n")
    for name, value, why in MATERIAL_FLAGS:
        o.append(f"inline constexpr unsigned short {name} = 0x{value:X};  // {why}\n")
    for i, name in enumerate(INSIDE):
        o.append(f"inline constexpr unsigned char {name} = {i};\n")
    # BaseFireBlock.fireDamage: two points in soul fire, one in fire (gen.py checks the two numbers) - the one
    # state of soul fire, for phys to tell the two apart by.
    soul_fire = report["minecraft:soul_fire"]["states"]
    if len(soul_fire) != 1:
        die("soul fire has more states than one: phys tells it from fire by its state")
    o.append(f"inline constexpr unsigned short kSoulFire = {soul_fire[0]['id']};  // the state of soul fire: "
             "kInsideFire burns by two points there\n")
    end_portal = report["minecraft:end_portal"]["states"]
    if len(end_portal) != 1 or game["blocks"]["minecraft:end_portal"]["hooks"].get("getEntityInsideCollisionShape") != "EndPortalBlock":
        die("the end portal has more states than one, or its getEntityInsideCollisionShape is another's: phys tells it by its state")
    o.append(f"inline constexpr unsigned short kEndPortal = {end_portal[0]['id']};  // the state of the end portal: "
             "kInsideTold only where its slab is met\n")
    o.append("// ---- kTagged[state]: what the tags of its block say.\n" + "".join(
        f"inline constexpr unsigned char {name} = 0x{1 << bit:X};  // #{tag}: {why}\n" for bit, (name, tag, why) in enumerate(TAG_FLAGS)) +
        "inline constexpr unsigned char kTagged[] = {\n#embed \"state_physics_tags.bin\"\n};\n")
    o.append(f"inline constexpr Material kMaterials[{len(materials)}] = {{\n")
    for old in order:
        fr, sp, ju, bo, f, inside, fall, reduction = materials[old]
        users = [block_names[b].split(":", 1)[1] for b in range(len(block_names)) if material_of[b] == old]
        note = ", ".join(users[:4]) + (f" and {len(users) - 4} more" if len(users) > 4 else "") if users else "some states of a block"
        o.append(f"    {{{cfloat32(fr)}, {cfloat32(sp)}, {cfloat32(ju)}, {cfloat32(bo)}, 0x{f:X}, {inside}, {fall}, "
                 f"{cfloat32(reduction)}}},  // {note}\n")
    o.append("};\n")
    o.append("\n// BlockState.isSuffocating(): a block an entity's head is in takes its breath (Entity.isInWall). A bit a state.\n"
             f"inline constexpr unsigned long long kSuffocating[{len(choking_words)}] = {{\n")
    for i in range(0, len(choking_words), 4):
        o.append("    " + ", ".join(f"0x{w:X}ull" for w in choking_words[i:i + 4]) + ",\n")
    o.append("};\nconstexpr bool suffocating(unsigned state) { return (kSuffocating[state >> 6] >> (state & 63)) & 1; }\n")

    o.append("""
// ---- collision shapes as vanilla holds them (VoxelShape): per axis a list of coordinates,
// and a bit per cell of the grid they cut. Indexed like the box lists (state::collision_of).
struct Shape {
    unsigned short coords;   // kShapeCoords: nx + 1 x coordinates, then ny + 1 of y, then nz + 1 of z
    unsigned short cells;    // kShapeCells: bit (x * ny + y) * nz + z is set for a full cell
    unsigned char nx, ny, nz;
};
""")
    o.append(f"inline constexpr Shape kShapes[{len(shapes)}] = {{\n")
    for sid, (co, ce, nx, ny, nz) in enumerate(records):
        o.append(f"    {{{co}, {ce}, {nx}, {ny}, {nz}}},\n")
    o.append(f"}};\ninline constexpr double kShapeCoords[{max(len(all_coords), 1)}] = {{\n")
    for i in range(0, len(all_coords), 8):
        o.append("    " + ", ".join(cdouble(c) for c in all_coords[i:i + 8]) + ",\n")
    o.append(f"}};\ninline constexpr unsigned long long kShapeCells[{max(len(all_cells), 1)}] = {{\n")
    for i in range(0, len(all_cells), 4):
        o.append("    " + ", ".join(f"0x{w:X}ull" for w in all_cells[i:i + 4]) + ",\n")
    o.append("};\n")

    # ---- entity types
    types = {t["name"]: t for t in game["entities"]["types"]}
    living_classes = {c for t in types.values() if "LivingEntity" in t["class"] for c in t["class"]} - {"Entity", "LivingEntity"}
    declared = living_declarations(version, living_classes)
    if declared != LIVING_DECLARES:
        changed = sorted(c for c in set(declared) | set(LIVING_DECLARES) if declared.get(c) != LIVING_DECLARES.get(c))
        die(f"living entity classes declare other movement methods than the physics port was written against: "
            f"{[(c, sorted(declared.get(c, ()))) for c in changed]} - read them, then update gen_physics.LIVING_DECLARES / OWN_MOVEMENT")
    import gen_mobs     # (which imports this module: at the head of the file neither would find the other)

    def unmoved(chain: list[str]) -> bool:
        """Whether nothing moves a type: it goes in a way of its own, and does not think yet."""
        return bool(set(chain) & (OWN_MOVEMENT | set(FLIES))) and not (
            "Mob" in chain and all(c in gen_mobs.PORTED_MOBS for c in chain[:chain.index("Mob")]))
    missing = (OWN_MOVEMENT | set(FLIES)) - living_classes
    if missing:
        die(f"gen_physics.OWN_MOVEMENT names classes no living entity type has any more: {sorted(missing)}")
    check_water_travel(version)
    simulating = simulation_declarations(version)
    if simulating != SIMULATION_DECLARES:
        die(f"other entity classes declare getMoveSimulationType than gen_physics.SIMULATION_DECLARES says: "
            f"{sorted(simulating ^ SIMULATION_DECLARES)} - read them, then update it and CLIENT_SIMULATED")
    shot_chains = {c for t in types.values() if t["class"][0] in SHOT_CLASSES for c in t["class"]} - {"Entity"}
    if {t["class"][0] for t in types.values()} & SHOT_CLASSES != SHOT_CLASSES:
        die(f"gen_physics.SHOT_CLASSES names classes no entity type has any more: "
            f"{sorted(SHOT_CLASSES - {t['class'][0] for t in types.values()})}")
    shot_declared = living_declarations(version, shot_chains)
    if shot_declared != SHOT_DECLARES:
        changed = sorted(c for c in set(shot_declared) | set(SHOT_DECLARES) if shot_declared.get(c) != SHOT_DECLARES.get(c))
        die(f"the classes of what flies declare other movement methods than the port was written against: "
            f"{[(c, sorted(shot_declared.get(c, ()))) for c in changed]} - read them, then update gen_physics.SHOT_DECLARES")
    check_flight(version)
    rows = {}
    flight = {}
    for name, t in types.items():
        chain = t["class"]
        attrs = t.get("attributes", {})
        mover = "kMoverNone"
        if chain[0] in SHOT_CLASSES:
            mover = "kMoverShot"            # (phys::kThrown, phys::kArrow)
        elif chain[0] == "ItemEntity":
            mover = "kMoverItem"            # (their gravity is a constant of each class: phys::kItem...)
        elif chain[0] == "PrimedTnt":
            mover = "kMoverTnt"
        elif chain[0] == "FallingBlockEntity":
            mover = "kMoverFallingBlock"
        elif chain[0] == "ExperienceOrb":
            mover = "kMoverOrb"             # (phys::kOrb, phys::orb_tick)
        elif chain[0] == "LightningBolt":
            mover = "kMoverBolt"            # (it is where it came down, for a second: server/lightning.cpp)
        elif chain[0] == "AreaEffectCloud":
            mover = "kMoverCloud"           # (it stays where it is, and has a tick: server/entities/clouds.cpp)
        elif chain[0] == "OminousItemSpawner":
            mover = "kMoverItemSpawner"     # (likewise: server/entities/item_spawners.cpp)
        elif "AbstractBoat" in chain:
            mover = "kMoverBoat"            # (Game::tick_boat: server/entities/boats.cpp)
        elif "AbstractMinecart" in chain:
            mover = "kMoverMinecart"        # (Game::tick_minecart: server/entities/minecarts.cpp)
        elif "LivingEntity" in chain:
            if "ArmorStand" in chain:
                mover = "kMoverArmorStand"
            elif not unmoved(chain):
                mover = "kMoverLiving"
            elif "EnderDragon" in chain:
                mover = "kMoverDragon"          # (Game::tick_dragon)
            if mover != "kMoverNone":
                # What a tick of physics reads of a living entity's attributes (phys::AttributeValues) is
                # its own, of its type's supplier until something changes it (gen_attributes.py: attributes.hpp)
                # - so each of them has to be there. And one it does not read: an entity is the size of its
                # type, and a type that is another size by itself would be moved as what it is not.
                for key in PHYSICS_ATTRIBUTES:
                    if key not in attrs:
                        die(f"{name}: no default {key}")
                if attrs.get("minecraft:scale") != 1.0:
                    die(f"{name}: default minecraft:scale is {attrs.get('minecraft:scale')}, the physics port moves it at 1")
        # ...and in a fluid: what its classes say (the tables above), each class of the chain that
        # declares a fluid method being one the port knows.
        fluid_methods = set(MOVE_METHODS[MOVE_METHODS.index("isPushedByFluid"):])
        if mover in ("kMoverLiving", "kMoverArmorStand"):
            for c in chain:
                if unsaid := sorted(m for m in declared.get(c, set()) & fluid_methods if c not in FLUID_WORDS.get(m, ())):
                    die(f"{name}: {c} declares {unsaid}, and the port has no word for it (gen_physics.FLUID_WORDS)")
        eye = t.get("eye_height")
        if not isinstance(eye, (int, float)) or not isinstance(t.get("fire_immune"), bool):
            die(f"{name}: gamedata/entities.json has no eye_height / fire_immune for it - run: mcgen.py gamedata")
        water, push, sink = next((WATER_TRAVEL[c] for c in chain if c in WATER_TRAVEL), ("kWaterDefault", None, 0.0))
        slow = next((WATER_SLOW_DOWN[c] for c in chain if c in WATER_SLOW_DOWN), 0.8)
        # Entity.getFluidJumpThreshold: (double) eyeHeight >= 0.4 ? 0.4 : 0.0 - Breeze's: its eye height, a float made a double
        eyes_high = bool(set(chain) & EYE_HIGH_JUMP_THRESHOLD)
        threshold = struct.unpack("f", struct.pack("f", eye))[0] if eyes_high else (0.4 if float(eye) >= 0.4 else 0.0)
        control = next((MOVE_CONTROL[c] for c in chain if c in MOVE_CONTROL), (0.0, 0.0))
        kept = (next((FALL_KEPT[c] for c in chain if c in FALL_KEPT), 1.0),
                next((FALL_KEPT_FIRST[c] for c in chain if c in FALL_KEPT_FIRST), 1.0))
        climber = bool(set(chain) & WALL_CLIMBERS)
        in_snow = bool(set(chain) & set(FREE_IN_SNOW))
        stays = bool(set(chain) & NEVER_MOVES)
        splash = next((SPLASH[c] for c in chain if c in SPLASH), "kSplashGeneric")
        source = next((SOUND_SOURCE[c] for c in chain if c in SOUND_SOURCE), 6)
        flight[entity_ids[name.split(":", 1)[1]]] = (name, flight_of(chain))
        rows[entity_ids[name.split(":", 1)[1]]] = (name, mover, bool(set(chain) & CLIENT_SIMULATED),
                                                   t["fire_immune"], not (set(chain) & NOT_PUSHED_BY_FLUID), water, slow, threshold,
                                                   control, splash, source, kept, climber, stays, bool(set(chain) & PUSHED_ANYHOW),
                                                   bool(set(chain) & LAVA_WALKERS), push or 0.0, sink, bool(set(chain) & DRIFTS),
                                                   eyes_high, in_snow)
    if sorted(rows) != list(range(len(entity_ids))):
        die("gamedata/entities.json does not list every entity type")
    o.append("""
// ---- how an entity type moves
""")
    for i, name in enumerate(MOVERS):
        o.append(f"inline constexpr unsigned char {name} = {i};\n")
    o.append("// Entity.getSwimSplashSound (gen_physics.SPLASH)\n")
    for i, name in enumerate(SPLASHES):
        o.append(f"inline constexpr unsigned char {name} = {i};\n")
    o.append("// LivingEntity.travelInWater, and the classes that have one of their own (gen_physics.WATER_TRAVEL)\n")
    for i, name in enumerate(WATER_TRAVELS):
        o.append(f"inline constexpr unsigned char {name} = {i};\n")
    o.append("""struct EntityPhysics {
    unsigned char mover;   // kMover*: whose tick moves it. kMoverNone: nothing here does (it stays where it is put)
    bool simulated;        // Entity.getMoveSimulationType() is SERVER_AND_CLIENT: a client moves it by itself between updates
    // ---- in a fluid
    bool fire_immune;      // EntityType.fireImmune()
    bool pushed_by_fluid;  // Entity.isPushedByFluid(): a current carries it
    unsigned char water_travel;  // kWater*: its travelInWater
    float water_slow_down; // LivingEntity.getWaterSlowDown()
    double jump_threshold; // Entity.getFluidJumpThreshold(): a fluid no deeper than this is shallow
    // What its MoveControl adds to its vertical velocity every tick, before it travels:
    double control_in_water;    // ...while it is in water (a frog floats up)
    double control_off_ground;  // ...while it is not on the ground (a drowned sinks, and falls faster)
    double fall_kept;      // what its aiStep leaves of the speed it falls with, a tick (a chicken: 0.6); 1: all of it
    double fall_kept_first;  // ...and what the head of its aiStep leaves, before LivingEntity's (a blaze: 0.6)
    bool wall_climber;     // a Spider: it climbs what it ran into (its own onClimbable), and no cobweb holds it
    bool never_moves;      // a Shulker: it has no velocity (getDeltaMovement is nought), and is where it is put
    bool pushed_anyhow;    // an AbstractHorse: its isPushable asks neither whether it lives nor whether its chunk ticks
    bool lava_walker;      // a Strider: lava is a floor to it (canStandOnFluid), and no fall
    float water_push;      // of one that glides, or swims: what its travelInWater gives moveRelative; 0: its own speed
    double water_sink;     // ...and what it sinks by, a tick, unless something keeps it up (phys::Body::keeps_up)
    bool drifts;           // a Squid: its travel is a move by its velocity, and no more
    bool shallow_to_eyes;  // a Breeze: its getFluidJumpThreshold is as high as its eyes are, whatever size it is
    bool free_in_snow;     // a Frostbite: powder snow does not hold it (its makeStuckInBlock)
    // ---- what is heard of it
    unsigned char splash;        // kSplash*: Entity.getSwimSplashSound()
    unsigned char sound_source;  // Entity.getSoundSource(): a SoundSource, by ordinal
};
""")
    o.append(f"inline constexpr EntityPhysics kEntity[entity_type::kCount] = {{\n")
    for i in range(len(rows)):
        (name, mover, simulated, fire_immune, pushed, water, slow, threshold, control, splash, source, kept, climber, stays, anyhow,
         on_lava, push, sink, drifts, eyes_high, in_snow) = rows[i]
        o.append(f"    {{{mover}, {'true' if simulated else 'false'}, "
                 f"{'true' if fire_immune else 'false'}, {'true' if pushed else 'false'}, {water}, {cfloat32(slow)}, "
                 f"{cdouble(threshold)}, {cdouble(control[0])}, {cdouble(control[1])}, {cdouble(kept[0])}, {cdouble(kept[1])}, {'true' if climber else 'false'}, {'true' if stays else 'false'}, {'true' if anyhow else 'false'}, {'true' if on_lava else 'false'}, "
                 f"{cfloat32(push)}, {cdouble(sink)}, {'true' if drifts else 'false'}, {'true' if eyes_high else 'false'}, {'true' if in_snow else 'false'}, {splash}, {source}}},  "
                 f"// {name.split(':', 1)[1]}\n")
    o.append("};\n\n// ---- what flies (gen_physics.FLIES): how its class moves, whether it thinks here yet or not. Nought of everything else.\n"
             "// LivingEntity.travel, or travelFlying in its place: at a speed of its own in the air, at what its mind walks at, or by\n"
             "// FLYING_SPEED in the air and in a fluid\n")
    for prefix, names in (("kAir", AIR_TRAVELS), ("kFlaps", FLAPS), ("kPushes", PUSHES)):
        for i, word in enumerate(names):
            o.append(f"inline constexpr unsigned char {prefix}{''.join(p.capitalize() for p in word.split('_'))} = {i};\n")
    o.append("""struct Flight {
    bool flies;                  // it is one of them
    unsigned char travel;        // kAir*
    float speed;                 // ...kAirFlies: in the air
    bool all_ways;               // omnidirectionalAirMover()
    bool grips;                  // LivingEntity.onClimbable is its own: a ladder and a vine hold it (Body::climbs, the game's to set)
    bool never_held;             // makeStuckInBlock does nothing
    bool passes_walls;           // it has no physics while it ticks
    bool acts_first;             // its aiStep moves it before LivingEntity's (Game::acts_first)
    bool never_pushed;           // isPushable() is false
    unsigned char pushes;        // kPushes*: whom its pushEntities pushes
    unsigned char flaps;         // kFlaps*: isFlapping()
    unsigned char flap_every;    // ...by time: in one tick of so many
    unsigned char flap_ahead;    // ...counted from its id times this
    double liquid_jump;          // jumpInLiquid: what it adds; 0: a Mob's
    double tick_keeps;           // what the tail of its tick leaves of its velocity up and down
};
""" + "inline constexpr Flight kFlight[entity_type::kCount] = {\n")
    for i in range(len(flight)):
        name, f = flight[i]
        word = lambda prefix, value: prefix + "".join(p.capitalize() for p in value.split("_"))     # noqa: E731
        o.append(f"    {{{', '.join('true' if v else 'false' for v in (bool(f),))}, {word('kAir', f.get('travel', 'living'))}, "
                 f"{cfloat32(f.get('speed', 0.0))}, " +
                 ", ".join("true" if v else "false" for v in (
                     f.get("all_ways"), bool(f) and f.get("grips", True), f.get("never_held"), f.get("passes_walls"), f.get("acts_first"),
                     not f.get("pushed", True))) +
                 f", {word('kPushes', f.get('pushes', 'everybody'))}, "
                 f"{word('kFlaps', f.get('flaps', 'by_way' if name == 'minecraft:chicken' else 'never'))}, {f.get('every', 0)}, "
                 f"{f.get('ahead', 0)}, {cdouble(f.get('liquid_jump', 0.0))}, {cdouble(f.get('tick_keeps', 1.0))}}},  // {name.split(':', 1)[1]}\n")
    o.append("};\n\n" + tags.named("kSnowWalkers", "entity_type", "powder_snow_walkable_mobs", "PowderSnowBlock.canEntityWalkOnPowderSnow."))
    o.append("\n}  // namespace proto::gen::physics\n")
    stats = {"materials": len(materials), "shapes_grid": sum(k == 3 for k in kinds),
             "movers": sum(r[1] != "kMoverNone" for r in rows.values())}
    return {"physics.hpp": "".join(o), "state_physics.bin": bytes(state), "state_physics_tags.bin": bytes(tagged_states), "_physics_stats": stats}
