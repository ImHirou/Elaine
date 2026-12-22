# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: game events - what is told to whoever listens (docs/conventions/game-events.md).

Emitted file:
  game_events.hpp   per game event - its id is static_ids.hpp's - how far it is told (its notificationRadius), its frequency
                    (VibrationSystem.getGameEventFrequency) and the tags a listener asks (#vibrations,
                    #ignore_vibrations_sneaking, #shrieker_can_listen); and the tags of blocks and items that muffle,
                    stop and answer a vibration.

Every method of the jar that posts one is named in POSTS below, with where this server posts the same - or, after
"left out:", why it does not. A method that is new, is gone, or posts another event stops the generator.
"""
from __future__ import annotations

import re
import zipfile

import mcgen
import pseudo
from mcgen import die, jar_for

FLAGS = [("kVibration", 1, "vibrations", "a sculk sensor hears it"),
         ("kIgnoredSneaking", 2, "ignore_vibrations_sneaking", "nobody hears it of who sneaks"),
         ("kShriekerHears", 4, "shrieker_can_listen", "a sculk shrieker hears it")]

# "Class.method": (its events, in the order of its code; where they are posted here). An event "*" is one the method is given.
POSTS: dict[str, tuple[str, str]] = {
    "CauldronInteractions.fillBucket": ("FLUID_PICKUP", "server/blocks/cauldrons.cpp"),
    "CauldronInteractions.emptyBucket": ("FLUID_PLACE", "server/blocks/cauldrons.cpp"),
    "CauldronInteractions.lambda$bootStrap$4": ("FLUID_PLACE", "server/blocks/cauldrons.cpp"),
    "CauldronInteractions.lambda$bootStrap$3": ("FLUID_PICKUP", "server/blocks/cauldrons.cpp"),
    "CauldronInteractions.lambda$bootStrap$0": ("FLUID_PLACE", "server/blocks/cauldrons.cpp"),
    "BlockTransformer.transformBlock": ("BLOCK_CHANGE BLOCK_CHANGE", "server/items/transformers.cpp"),
    "DispenseItemBehavior$13.execute": ("FLUID_PLACE", "left out: a dispenser does nothing with a bottle of water"),
    "DispenseItemBehavior$4.execute": ("FLUID_PICKUP", "server/redstone/dispensers.cpp"),
    "DispenseItemBehavior$6.execute": ("ENTITY_PLACE", "server/redstone/dispensers.cpp"),
    "DispenseItemBehavior$7.execute": ("BLOCK_PLACE", "server/blocks/golems.cpp"),
    "DispenseItemBehavior$8.execute": ("BLOCK_PLACE", "server/blocks/golems.cpp"),
    "DispenseItemBehavior$9.takeLiquid": ("FLUID_PICKUP", "left out: a dispenser does nothing with a glass bottle"),
    "FlintAndSteelDispenseItemBehavior.execute": ("BLOCK_PLACE BLOCK_CHANGE", "server/redstone/dispensers.cpp"),
    "ShearsDispenseItemBehavior.tryShearBeehive": ("SHEAR", "left out: a dispenser does nothing with shears"),
    "ShearsDispenseItemBehavior.tryShearEntity": ("SHEAR", "left out: a dispenser does nothing with shears"),
    "SpawnEggItemBehavior.execute": ("ENTITY_PLACE", "left out: a dispenser does nothing with a spawn egg"),
    "ServerPlayer.die": ("ENTITY_DIE", "server/entities/damage.cpp"),
    "Entity.kill": ("ENTITY_DIE", "server/entities/damage.cpp"),
    "Entity.restituteMovementAfterCollisions": ("BOUNCE", "server/entities/steps.cpp, told by phys::Body"),
    "Entity.applyMovementEmissionAndPlaySound": ("SWIM", "server/entities/steps.cpp, told by phys::Body"),
    "Entity.vibrationAndSoundEffectsFromBlock": ("STEP", "server/entities/steps.cpp, told by phys::Body"),
    "Entity.processFlappingMovement": ("FLAP", "server/entities/steps.cpp, told by phys::Body: a chicken's (left out: what flaps by the count of its ticks - an allay, a bat, a bee, a phantom, a vex -, a parrot, a dragon: none has a mind here)"),
    "Entity.gameEvent": ("* *", "Game::game_event_of"),
    "Entity.checkFallDamage": ("HIT_GROUND", "server/entities/steps.cpp, told by phys::Body"),
    "Entity.doWaterSplashEffect": ("SPLASH", "server/entities/steps.cpp, told by phys::Body"),
    "Entity.interact": ("ENTITY_ACTION ENTITY_INTERACT", "left out: no leash is here"),
    "Entity.dropAllLeashConnections": ("SHEAR", "left out: no leash is here"),
    "Entity.startRiding": ("ENTITY_MOUNT", "left out: nothing rides"),
    "Entity.removeVehicle": ("ENTITY_DISMOUNT", "left out: nothing rides"),
    "LightningBolt.tick": ("LIGHTNING_STRIKE", "left out: no lightning is here"),
    "LivingEntity.onEquipItem": ("EQUIP/UNEQUIP", "server/mobs/pickup.cpp, server/items/inventory_actions.cpp, server/blocks/block_actions.cpp"),
    "LivingEntity.die": ("ENTITY_DIE", "server/entities/damage.cpp"),
    "LivingEntity.actuallyHurt": ("ENTITY_DAMAGE", "server/entities/damage.cpp"),
    "LivingEntity.updateFallFlying": ("ELYTRA_GLIDE", "server/entities/damage.cpp"),
    "Mob.ate": ("EAT", "server/mobs/mob_animals.cpp"),
    "Mob.shearItem": ("SHEAR", "left out: shears take nothing off what a mob wears here"),
    "Mob.interact": ("ENTITY_INTERACT ENTITY_INTERACT", "server/mobs/interact.cpp"),
    "OminousItemSpawner.spawnItem": ("ENTITY_PLACE", "left out: no trial spawner works here"),
    "HarvestFarmland.tick": ("BLOCK_PLACE", "left out: it has no mind here"),
    "TryLaySpawnOnFluidNearLand.lambda$create$2": ("BLOCK_PLACE", "server/mobs/behaviors_water.cpp"),
    "Armadillo.customServerAiStep": ("ENTITY_PLACE", "server/mobs/mob_armadillo.cpp"),
    "Armadillo.rollUp": ("ENTITY_ACTION", "server/mobs/mob_armadillo.cpp"),
    "Armadillo.rollOut": ("ENTITY_ACTION", "server/mobs/mob_armadillo.cpp"),
    "Armadillo.brushOffScute": ("ENTITY_INTERACT", "server/mobs/mob_armadillo.cpp"),
    "Camel.handleStartJump": ("ENTITY_ACTION", "left out: nothing rides"),
    "Camel.handleEating": ("EAT", "server/mobs/mob_camel.cpp"),
    "Camel.sitDown": ("ENTITY_ACTION", "server/mobs/mob_camel.cpp"),
    "Camel.standUp": ("ENTITY_ACTION", "server/mobs/mob_camel.cpp"),
    "Camel.standUpInstantly": ("ENTITY_ACTION", "server/mobs/mob_camel.cpp"),
    "Chicken.aiStep": ("ENTITY_PLACE", "server/mobs/mob_animals.cpp"),
    "MushroomCow.mobInteract": ("SHEAR", "server/mobs/mob_animals.cpp"),
    "AbstractHorse.handleEating": ("EAT", "left out: it has no mind here"),
    "Fox$FoxEatBerriesGoal.pickSweetBerries": ("BLOCK_CHANGE", "left out: it has no mind here"),
    "CopperGolem.mobInteract": ("SHEAR", "left out: it has no mind here"),
    "SnowGolem.aiStep": ("BLOCK_PLACE", "server/mobs/mob_snow_golem.cpp"),
    "SnowGolem.mobInteract": ("SHEAR", "server/mobs/mob_animals.cpp"),
    "AbstractNautilus.handleStartJump": ("ENTITY_ACTION", "left out: nothing rides"),
    "Panda.handleEating": ("EAT", "left out: it has no mind here"),
    "Rabbit$RaidGardenGoal.tick": ("BLOCK_CHANGE", "left out: it has no mind here"),
    "Sheep.mobInteract": ("SHEAR", "server/mobs/mob_animals.cpp"),
    "Sniffer.emitDiggingParticles": ("ENTITY_ACTION", "server/mobs/mob_sniffer.cpp"),
    "Turtle$TurtleLayEggGoal.tick": ("BLOCK_PLACE", "left out: it has no mind here"),
    "Turtle.aiStep": ("ENTITY_ACTION", "left out: it has no mind here"),
    "Wolf.tick": ("ENTITY_ACTION", "left out: it has no mind here"),
    "EnderDragon.kill": ("ENTITY_DIE", "left out: it has no mind here"),
    "EnderDragon.tickDeath": ("ENTITY_DIE", "left out: it has no mind here"),
    "ArmorStand.hurtServer": ("ENTITY_DAMAGE", "server/entities/damage.cpp"),
    "ArmorStand.causeDamage": ("ENTITY_DAMAGE", "server/entities/damage.cpp"),
    "ArmorStand.kill": ("ENTITY_DIE", "server/entities/damage.cpp"),
    "BlockAttachedEntity.kill": ("ENTITY_DIE", "left out: nothing hangs on a block here"),
    "ItemFrame.hurtServer": ("BLOCK_CHANGE", "left out: nothing hangs on a block here"),
    "ItemFrame.dropItem": ("BLOCK_CHANGE", "left out: nothing hangs on a block here"),
    "ItemFrame.interact": ("BLOCK_CHANGE BLOCK_CHANGE", "left out: nothing hangs on a block here"),
    "LeashFenceKnotEntity.interact": ("BLOCK_ATTACH", "left out: no leash is here"),
    "ItemEntity.hurtServer": ("ENTITY_DAMAGE", "server/entities/damage.cpp"),
    "Creeper.tick": ("PRIME_FUSE", "server/mobs/mob_monsters.cpp"),
    "Enderman$EndermanLeaveBlockGoal.tick": ("BLOCK_PLACE", "server/mobs/mob_enderman.cpp"),
    "Enderman$EndermanTakeBlockGoal.tick": ("BLOCK_DESTROY", "server/mobs/mob_enderman.cpp"),
    "Enderman.teleport": ("TELEPORT", "server/mobs/mob_enderman.cpp"),
    "Ravager.roar": ("ENTITY_ACTION", "left out: it has no mind here"),
    "Shulker.teleportSomewhere": ("TELEPORT", "server/mobs/mob_shulker.cpp"),
    "Shulker.setRawPeekAmount": ("CONTAINER_CLOSE CONTAINER_OPEN", "server/mobs/mob_shulker.cpp"),
    "Witch.aiStep": ("DRINK", "left out: it has no mind here"),
    "Creaking.hurtServer": ("ENTITY_ACTION", "left out: it has no mind here"),
    "Creaking.aiStep": ("ENTITY_ACTION", "left out: it has no mind here"),
    "Creaking.activate": ("ENTITY_ACTION", "left out: it has no mind here"),
    "Creaking.deactivate": ("ENTITY_ACTION", "left out: it has no mind here"),
    "SulfurCube.primeTime": ("PRIME_FUSE", "left out: it has no mind here"),
    "SulfurCube.mobInteract": ("SHEAR ENTITY_INTERACT", "left out: it has no mind here"),
    "Evoker$EvokerAttackSpellGoal.createSpellEntity": ("ENTITY_PLACE", "left out: it has no mind here"),
    "Evoker$EvokerSummonSpellGoal.performSpellCasting": ("ENTITY_PLACE", "left out: it has no mind here"),
    "Bogged.mobInteract": ("SHEAR", "server/mobs/mob_animals.cpp"),
    "Player.actuallyHurt": ("ENTITY_DAMAGE", "server/entities/damage.cpp"),
    "Player.interactOn": ("ENTITY_INTERACT", "server/mobs/interact.cpp"),
    "FireworkRocketEntity.explode": ("EXPLODE", "left out: no firework flies"),
    "Projectile.tick": ("PROJECTILE_SHOOT", "server/entities/projectiles.cpp"),
    "Projectile.onHit": ("PROJECTILE_LAND PROJECTILE_LAND", "server/entities/projectiles.cpp"),
    "ShulkerBullet.destroy": ("ENTITY_DAMAGE", "server/mobs/mob_shulker.cpp"),
    "VehicleEntity.hurtServer": ("ENTITY_DAMAGE", "left out: no boat, no minecart"),
    "AbstractBoat.onAboveBubbleColumn": ("SPLASH", "left out: no boat, no minecart"),
    "AbstractChestBoat.interact": ("CONTAINER_OPEN", "left out: no boat, no minecart"),
    "AbstractChestBoat.openCustomInventoryScreen": ("CONTAINER_OPEN", "left out: no boat, no minecart"),
    "AbstractChestBoat.stopOpen": ("CONTAINER_CLOSE", "left out: no boat, no minecart"),
    "MinecartChest.stopOpen": ("CONTAINER_CLOSE", "left out: no boat, no minecart"),
    "MinecartChest.interact": ("CONTAINER_OPEN", "left out: no boat, no minecart"),
    "ArmorStandItem.useOn": ("ENTITY_PLACE", "left out: its item does nothing here"),
    "BlockItem.place": ("BLOCK_PLACE", "server/blocks/block_actions.cpp, server/blocks/shulker_boxes.cpp"),
    "BoatItem.use": ("ENTITY_PLACE", "left out: no boat, no minecart"),
    "BottleItem.use": ("FLUID_PICKUP FLUID_PICKUP", "left out: its item does nothing here"),
    "BucketItem.use": ("FLUID_PICKUP", "server/items/buckets.cpp"),
    "BucketItem.playEmptySound": ("FLUID_PLACE", "server/items/buckets.cpp"),
    "CushionItem.useOn": ("ENTITY_PLACE", "left out: its item does nothing here"),
    "EndCrystalItem.useOn": ("ENTITY_PLACE", "left out: its item does nothing here"),
    "EnderEyeItem.use": ("PROJECTILE_SHOOT", "left out: its item does nothing here"),
    "FireChargeItem.useOn": ("BLOCK_CHANGE BLOCK_PLACE", "server/blocks/candles.cpp"),
    "FlintAndSteelItem.useOn": ("BLOCK_CHANGE BLOCK_PLACE", "server/blocks/candles.cpp"),
    "HangingEntityItem.useOn": ("ENTITY_PLACE", "left out: nothing hangs on a block here"),
    "HoneycombItem.lambda$useOn$0": ("BLOCK_CHANGE BLOCK_CHANGE", "server/items/transformers.cpp"),
    "InstrumentItem.play": ("INSTRUMENT_PLAY", "left out: its item does nothing here"),
    "ItemStack.causeUseVibration": ("*", "server/items/eating.cpp"),
    "JukeboxPlayable.tryInsertIntoJukebox": ("BLOCK_CHANGE", "server/blocks/jukeboxes.cpp"),
    "JukeboxSongPlayer.stop": ("JUKEBOX_STOP_PLAY", "server/blocks/jukeboxes.cpp"),
    "JukeboxSongPlayer.tick": ("JUKEBOX_PLAY", "server/blocks/jukeboxes.cpp"),
    "LeadItem.bindPlayerMobs": ("BLOCK_ATTACH", "left out: no leash is here"),
    "MinecartItem.useOn": ("ENTITY_PLACE", "left out: no boat, no minecart"),
    "MobBucketItem.checkExtraContent": ("ENTITY_PLACE", "left out: its item does nothing here"),
    "PotionItem.useOn": ("FLUID_PLACE", "left out: its item does nothing here"),
    "ShearsItem.useOn": ("BLOCK_CHANGE", "left out: its item does nothing here"),
    "SolidBucketItem.emptyContents": ("FLUID_PLACE", "left out: a dispenser does nothing with a full bucket"),
    "SpawnEggItem.useOn": ("BLOCK_CHANGE", "server/blocks/spawners.cpp"),
    "SpawnEggItem.spawnMob": ("ENTITY_PLACE", "server/items/spawn_eggs.cpp"),
    "Consumable.onConsume": ("DRINK/EAT", "server/items/eating.cpp"),
    "TeleportRandomlyConsumeEffect.apply": ("TELEPORT", "server/items/eating.cpp"),
    "ReplaceBlock.lambda$apply$1": ("*", "left out: no enchantment changes blocks here"),
    "ReplaceDisk.lambda$apply$1": ("*", "left out: no enchantment changes blocks here"),
    "SetBlockProperties.lambda$apply$0": ("*", "left out: no enchantment changes blocks here"),
    "BaseSpawner.serverTick": ("ENTITY_PLACE", "server/blocks/spawners.cpp"),
    "Level.destroyBlock": ("BLOCK_DESTROY", "server/blocks/block_updates.cpp"),
    "LevelAccessor.gameEvent": ("* * * *", "Game::game_event"),
    "ServerExplosion.explode": ("EXPLODE", "server/entities/explosion.cpp"),
    "AbstractCandleBlock.extinguish": ("BLOCK_CHANGE", "server/blocks/candles.cpp"),
    "BasePressurePlateBlock.checkPressed": ("BLOCK_DEACTIVATE BLOCK_ACTIVATE", "server/redstone/detectors.cpp"),
    "BeehiveBlock.useItemOn": ("SHEAR FLUID_PICKUP", "server/blocks/hives.cpp"),
    "BellBlock.attemptToRing": ("BLOCK_CHANGE", "server/blocks/bells.cpp"),
    "BigDripleafBlock.setTilt": ("BLOCK_CHANGE", "server/blocks/dripleaf.cpp"),
    "Block.playerWillDestroy": ("BLOCK_DESTROY", "server/blocks/mining.cpp"),
    "BrushableBlock.onBrokenAfterFall": ("BLOCK_DESTROY", "server/blocks/falling.cpp"),
    "ButtonBlock.press": ("BLOCK_ACTIVATE", "server/redstone/switches.cpp"),
    "ButtonBlock.checkPressed": ("BLOCK_ACTIVATE/BLOCK_DEACTIVATE", "server/redstone/switches.cpp"),
    "CakeBlock.useItemOn": ("BLOCK_CHANGE", "server/blocks/candles.cpp"),
    "CakeBlock.eat": ("EAT BLOCK_DESTROY", "server/blocks/block_entities.cpp"),
    "CampfireBlock.douse": ("BLOCK_CHANGE", "server/blocks/campfires.cpp"),
    "CauldronBlock.handlePrecipitation": ("BLOCK_CHANGE BLOCK_CHANGE", "server/blocks/cauldrons.cpp"),
    "CauldronBlock.receiveStalactiteDrip": ("BLOCK_CHANGE BLOCK_CHANGE", "server/blocks/cauldrons.cpp"),
    "CaveVines.use": ("BLOCK_CHANGE", "server/blocks/growers.cpp"),
    "ChiseledBookShelfBlock.removeBook": ("BLOCK_CHANGE", "server/blocks/bookshelves.cpp"),
    "ComposterBlock.empty": ("BLOCK_CHANGE", "server/blocks/clicked.cpp"),
    "ComposterBlock.addLayer": ("BLOCK_CHANGE", "server/blocks/clicked.cpp"),
    "CopperGolemStatueBlock.updatePose": ("BLOCK_CHANGE", "server/blocks/statues.cpp"),
    "DaylightDetectorBlock.useWithoutItem": ("BLOCK_CHANGE", "server/redstone/switches.cpp"),
    "DecoratedPotBlock.useItemOn": ("BLOCK_CHANGE", "server/blocks/decorated_pots.cpp"),
    "DecoratedPotBlock.useWithoutItem": ("BLOCK_CHANGE", "server/blocks/decorated_pots.cpp"),
    "DispenserBlock.dispenseFrom": ("BLOCK_ACTIVATE", "server/redstone/dispensers.cpp"),
    "DoorBlock.useWithoutItem": ("BLOCK_OPEN/BLOCK_CLOSE", "server/blocks/openables.cpp"),
    "DoorBlock.setOpen": ("BLOCK_OPEN/BLOCK_CLOSE", "server/blocks/openables.cpp"),
    "DoorBlock.neighborChanged": ("BLOCK_OPEN/BLOCK_CLOSE", "server/blocks/openables.cpp"),
    "DriedGhastBlock.tick": ("BLOCK_CHANGE", "server/blocks/statues.cpp"),
    "DriedGhastBlock.tickWaterlogged": ("BLOCK_CHANGE", "server/blocks/statues.cpp"),
    "EyeblossomBlock.tryChangingState": ("BLOCK_CHANGE", "server/blocks/dripleaf.cpp"),
    "FarmlandBlock.turnToBaseBlock": ("BLOCK_CHANGE", "server/blocks/crops.cpp"),
    "FenceGateBlock.useWithoutItem": ("BLOCK_OPEN/BLOCK_CLOSE", "server/blocks/openables.cpp"),
    "FenceGateBlock.onExplosionHit": ("BLOCK_CLOSE/BLOCK_OPEN", "server/blocks/openables.cpp"),
    "FenceGateBlock.neighborChanged": ("BLOCK_OPEN/BLOCK_CLOSE", "server/blocks/openables.cpp"),
    "FlowerPotBlock.useItemOn": ("BLOCK_CHANGE", "server/blocks/pots.cpp"),
    "FlowerPotBlock.useWithoutItem": ("BLOCK_CHANGE", "server/blocks/pots.cpp"),
    "IceBlock.melt": ("BLOCK_DESTROY", "server/blocks/ice.cpp"),
    "LayeredCauldronBlock.lowerFillLevel": ("BLOCK_CHANGE", "server/blocks/cauldrons.cpp"),
    "LayeredCauldronBlock.handlePrecipitation": ("BLOCK_CHANGE", "server/blocks/cauldrons.cpp"),
    "LayeredCauldronBlock.receiveStalactiteDrip": ("BLOCK_CHANGE", "server/blocks/cauldrons.cpp"),
    "LecternBlock.resetBookState": ("BLOCK_CHANGE", "server/blocks/lecterns.cpp"),
    "LeverBlock.pull": ("BLOCK_ACTIVATE/BLOCK_DEACTIVATE", "server/redstone/switches.cpp"),
    "NoteBlock.playNote": ("NOTE_BLOCK_PLAY", "server/redstone/detectors.cpp"),
    "PathBlock.turnToBaseBlock": ("BLOCK_CHANGE", "server/blocks/crops.cpp"),
    "PointedDripstoneBlock.maybeTransferFluid": ("BLOCK_CHANGE", "server/blocks/speleothems.cpp"),
    "PotentSulfurBlock.onPlace": ("BLOCK_ACTIVATE", "server/blocks/geysers.cpp"),
    "PumpkinBlock.useItemOn": ("SHEAR", "server/blocks/block_entities.cpp"),
    "RespawnAnchorBlock.charge": ("BLOCK_CHANGE", "server/blocks/clicked.cpp"),
    "SculkSensorBlock.activate": ("SCULK_SENSOR_TENDRILS_CLICKING", "server/blocks/sculk_sensors.cpp"),
    "SculkSensorBlock.tryResonateVibration": ("*", "server/blocks/sculk_sensors.cpp"),
    "ShelfBlock.neighborChanged": ("BLOCK_ACTIVATE/BLOCK_DEACTIVATE", "server/blocks/shelves.cpp"),
    "SignBlock.useItemOn": ("BLOCK_CHANGE", "server/blocks/signs.cpp"),
    "SnifferEggBlock.onPlace": ("BLOCK_PLACE", "server/blocks/eggs.cpp"),
    "SnowLayerBlock.randomTick": ("BLOCK_DESTROY", "server/blocks/attached.cpp"),
    "SweetBerryBushBlock.randomTick": ("BLOCK_CHANGE", "server/blocks/growers.cpp"),
    "SweetBerryBushBlock.useWithoutItem": ("BLOCK_CHANGE", "server/blocks/growers.cpp"),
    "TntBlock.prime": ("PRIME_FUSE", "server/entities/explosion.cpp"),
    "TrapDoorBlock.playSound": ("BLOCK_OPEN/BLOCK_CLOSE", "server/blocks/openables.cpp"),
    "TripWireBlock.playerWillDestroy": ("SHEAR", "server/blocks/mining.cpp"),
    "TripWireHookBlock.emitState": ("BLOCK_ACTIVATE BLOCK_DEACTIVATE BLOCK_ATTACH BLOCK_DETACH", "server/redstone/detectors.cpp"),
    "TurtleEggBlock.decreaseEggs": ("BLOCK_DESTROY", "server/blocks/eggs.cpp"),
    "TurtleEggBlock.randomTick": ("BLOCK_CHANGE BLOCK_DESTROY", "server/blocks/eggs.cpp"),
    "BeehiveBlockEntity.addOccupant": ("BLOCK_CHANGE", "left out: it has no mind here"),
    "BeehiveBlockEntity.releaseOccupant": ("BLOCK_CHANGE", "server/blocks/hives.cpp"),
    "CampfireBlockEntity.cookTick": ("BLOCK_CHANGE", "server/blocks/campfires.cpp"),
    "CampfireBlockEntity.placeFood": ("BLOCK_CHANGE", "server/blocks/campfires.cpp"),
    "ChiseledBookShelfBlockEntity.updateState": ("BLOCK_CHANGE", "server/blocks/bookshelves.cpp"),
    "ContainerOpenersCounter.incrementOpeners": ("CONTAINER_OPEN", "server/blocks/block_entities.cpp"),
    "ContainerOpenersCounter.decrementOpeners": ("CONTAINER_CLOSE", "server/blocks/block_entities.cpp"),
    "ContainerOpenersCounter.recheckOpeners": ("CONTAINER_OPEN CONTAINER_CLOSE", "server/blocks/block_entities.cpp"),
    "CreakingHeartBlockEntity.spawnProtector": ("ENTITY_PLACE", "left out: it has no mind here"),
    "CreakingHeartBlockEntity.lambda$creakingHurt$0": ("BLOCK_PLACE", "left out: it has no mind here"),
    "JukeboxBlockEntity.notifyItemChangedInJukebox": ("BLOCK_CHANGE", "server/blocks/jukeboxes.cpp"),
    "JukeboxBlockEntity.setRemoved": ("JUKEBOX_STOP_PLAY", "server/blocks/jukeboxes.cpp (but not of one whose chunk is unloaded)"),
    "PotentSulfurBlockEntity.lambda$static$4": ("BLOCK_DEACTIVATE", "server/blocks/geysers.cpp"),
    "SculkShriekerBlockEntity.shriek": ("SHRIEK", "server/blocks/sculk_shriekers.cpp"),
    "ShelfBlockEntity.setChanged": ("*", "server/blocks/shelves.cpp, server/redstone/hoppers.cpp"),
    "ShulkerBoxBlockEntity.startOpen": ("CONTAINER_OPEN", "server/blocks/shulker_boxes.cpp"),
    "ShulkerBoxBlockEntity.stopOpen": ("CONTAINER_CLOSE", "server/blocks/shulker_boxes.cpp"),
    "TrialSpawner.spawnMob": ("ENTITY_PLACE", "left out: no trial spawner works here"),
    "PistonBaseBlock.triggerEvent": ("BLOCK_ACTIVATE BLOCK_DEACTIVATE", "server/redstone/pistons.cpp"),
    "PistonBaseBlock.moveBlocks": ("BLOCK_DESTROY", "server/redstone/pistons.cpp"),
}


def _called(version: str) -> dict[str, str]:
    """Every method that calls a gameEvent(..) of the jar's: "Class.method" -> the events it names, in order."""
    out: dict[str, str] = {}
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        classes = [n[:-6].replace("/", ".") for n in sorted(z.namelist())
                   if n.startswith("net/minecraft/") and n.endswith(".class") and b"gameEvent" in z.read(n)]
    for fq in classes:
        method = None
        for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [fq]), None, fields=False).splitlines():
            if m := re.match(r"^  (?! )(?:.* )?([\w$<>]+)\(.*\) \{$", line):
                method = m.group(1)
            elif method and re.search(r"[.]gameEvent\(", line) and ".gameEvent()" not in line:
                events = re.findall(r"GameEvent\.([A-Z_0-9]+)", line.split("gameEvent(", 1)[1])
                key = f"{fq.rsplit('.', 1)[1]}.{method}"
                out[key] = " ".join(filter(None, [out.get(key, ""), "/".join(events) or "*"]))
    return out


def _bits(ids: list[int], count: int) -> str:
    words = [0] * ((count + 63) // 64)
    for i in ids:
        words[i // 64] |= 1 << (i % 64)
    return f"[{len(words)}] = {{{', '.join(f'0x{w:x}ull' if w else '0' for w in words)}}};"


def emit(hdr: str, version: str, static_regs: dict, event_tags: dict[str, list[int]], block_tags: dict[str, list[int]],
         item_tags: dict[str, list[int]], components) -> str:
    ids = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:game_event"]["entries"].items()}
    names = sorted(ids, key=ids.get)
    if [ids[n] for n in names] != list(range(len(names))):
        die("minecraft:game_event: protocol ids are not 0..n-1")

    # ---- GameEvent's constants: how far each is told
    radius: dict[str, int] = {}
    field: dict[str, str] = {}
    default = None
    text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, ["net.minecraft.world.level.gameevent.GameEvent"]), None, fields=False)
    for line in text.splitlines():
        if m := re.fullmatch(r"\s+return register\(name, (\d+)\);", line):
            default = int(m.group(1))
    for line in text.splitlines():
        if m := re.fullmatch(r'\s+([A-Z_0-9]+) = register\("(\w+)"(?:, (\d+))?\);', line):
            field[m.group(1)] = m.group(2)
            radius[m.group(2)] = int(m.group(3)) if m.group(3) else default
    if set(radius) != set(names) or None in radius.values():
        die("gen_events: GameEvent's constants are not made the way they are read here")

    # ---- VibrationSystem.VIBRATION_FREQUENCY_FOR_EVENT; and RESONANCE_EVENTS, the i-th of frequency i + 1
    frequency = dict.fromkeys(names, 0)
    resonance: dict[int, str] = {}
    text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, ["net.minecraft.world.level.gameevent.vibrations.VibrationSystem"]),
                         None, fields=False)
    for line in text.splitlines():
        if m := re.fullmatch(r"\s+map\.put\(GameEvent\.([A-Z_0-9]+)\.key\(\), (\d+)\);", line):
            frequency[field[m.group(1)]] = int(m.group(2))
        elif m := re.fullmatch(r"\s+new ResourceKey\[15\]\[(\d+)\] = GameEvent\.([A-Z_0-9]+)\.key\(\);", line):
            resonance[int(m.group(1)) + 1] = field[m.group(2)]
    if sorted(resonance) != list(range(1, 16)) or "map.put(getResonanceEventByFrequency(i), i);" not in text or \
            "map.defaultReturnValue(0);" not in text:
        die("gen_events: VibrationSystem's frequencies are not made the way they are read here")
    for i, name in resonance.items():
        frequency[name] = i
    tag = lambda tags, name: tags.get(f"minecraft:{name}") or die(f"gen_events: the tag #{name} is empty or gone")
    if silent := [n for n in names if ids[n] in tag(event_tags, "vibrations") and not frequency[n]]:
        die(f"gen_events: {silent} are #vibrations of no frequency: read VibrationSystem again")

    # ---- SculkSensorBlock.RESONANCE_PITCH_BEND: the note each frequency rings at (NoteBlock.getPitchFromNote)
    text = pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, ["net.minecraft.world.level.block.SculkSensorBlock"]), None,
                         fields=False)
    notes = [int(m.group(2)) for m in re.finditer(r"new int\[16\]\[(\d+)\] = (\d+);", text)]
    if len(notes) != 16 or "arr[i] = NoteBlock.getPitchFromNote(toneMap[i]);" not in text:
        die("gen_events: SculkSensorBlock.RESONANCE_PITCH_BEND is not made the way it is read here")

    # ---- who posts one
    called = _called(version)
    problems = [f"{k} posts {called[k]}: not entered" for k in sorted(set(called) - set(POSTS))]
    problems += [f"{k} is entered and posts none" for k in sorted(set(POSTS) - set(called))]
    problems += [f"{k} posts {called[k]}, entered as {POSTS[k][0]}" for k in sorted(set(called) & set(POSTS)) if called[k] != POSTS[k][0]]
    if problems:
        die("gen_events: what posts a game event is not what was read (mcgen.py pseudo; then gen_events.POSTS, and "
            "docs/conventions/game-events.md):\n       " + "\n       ".join(problems))

    n_blocks = len(static_regs["minecraft:block"]["entries"])
    n_items = len(static_regs["minecraft:item"]["entries"])
    o = [hdr, """
#include "static_ids.hpp"

// minecraft:game_event: what is told to whoever listens about (server/game_events.cpp), and what a listener asks of it
// (server/vibrations.cpp).
namespace proto::gen::game_event {
"""]
    o += [f"inline constexpr unsigned char {c} = {bit};  // #{t}: {why}\n" for c, bit, t, why in FLAGS]
    o.append("""struct Row {
    unsigned char radius;     // GameEvent.notificationRadius
    unsigned char frequency;  // VibrationSystem.getGameEventFrequency: 0 for none
    unsigned char flags;
};
inline constexpr Row kRows[kCount] = {
""")
    for n in names:
        bits = sum(bit for _, bit, t, _ in FLAGS if ids[n] in tag(event_tags, t))
        o.append(f"    {{{radius[n]}, {frequency[n]}, {bits}}},  // {n}\n")
    o.append("};\n")
    o.append("// VibrationSystem.getResonanceEventByFrequency, by the frequency (of nought there is none).\n")
    o.append(f"inline constexpr unsigned char kResonance[16] = {{0, {', '.join(str(ids[resonance[i]]) for i in range(1, 16))}}};\n")
    o.append("// SculkSensorBlock.RESONANCE_PITCH_BEND, by the frequency, as notes (NoteBlock.getPitchFromNote).\n")
    o.append(f"inline constexpr unsigned char kResonanceNote[16] = {{{', '.join(map(str, notes))}}};\n")
    o.append("// By block id, a bit each: #dampens_vibrations, #occludes_vibration_signals, #vibration_resonators - and by item id.\n")
    for cname, name in (("kDampens", "dampens_vibrations"), ("kOccludes", "occludes_vibration_signals"),
                        ("kResonates", "vibration_resonators")):
        o.append(f"inline constexpr unsigned long long {cname}{_bits(tag(block_tags, name), n_blocks)}\n")
    o.append(f"inline constexpr unsigned long long kDampensItem{_bits(tag(item_tags, 'dampens_vibrations'), n_items)}\n")
    # UseEffects of the report of an item's own components: an entry is written only where it is not UseEffects.DEFAULT's (which
    # is heard); an item without the component is not heard either (ItemStack.causeUseVibration).
    unheard = []
    for name, entry in static_regs["minecraft:item"]["entries"].items():
        effects = None if name == "minecraft:air" else components(name).get("minecraft:use_effects")
        if effects is None or effects.get("interact_vibrations") is False:
            unheard.append(entry["protocol_id"])
    o.append("// By item id: whose use nobody hears (its use_effects: interact_vibrations - a spear's).\n")
    o.append(f"inline constexpr unsigned long long kUsedUnheard{_bits(sorted(unheard), n_items)}\n")
    o.append("template <unsigned N>\nconstexpr bool in(const unsigned long long (&set)[N], unsigned id) {\n"
             "    return (set[id / 64] >> (id % 64) & 1) != 0;\n}\n")
    o.append("\n}  // namespace proto::gen::game_event\n")
    return "".join(o)
