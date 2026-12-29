// SPDX-License-Identifier: GPL-3.0-or-later
// Entity physics: where an entity that moves by itself is the next tick.
//
// A port of the parts of vanilla (26.4) that decide it, each read from the jar:
//   Entity.move, collide (world/collide.*), setOnGroundWithMovement / checkSupportingBlock,
//   getOnPos, getBlockSpeedFactor, restituteMovementAfterCollisions,
//   applyEffectsFromBlocks / checkInsideBlocks (BlockGetter.forEachBlockIntersectedBetween),
//   updateFallDistanceAndCheckFallDamage, checkFallDamage (behind the effects),
//   makeStuckInBlock, moveTowardsClosestSpace, push                      ->  move(), effects, push_impulse()
//   ItemEntity.tick                                                      ->  item_tick()
//   PrimedTnt.tick                                                       ->  tnt_tick()
//   FallingBlockEntity.tick (how it moves)                               ->  falling_move()
//   ExperienceOrb.tick (how it moves), setUnderwaterMovement,
//   followNearbyPlayer (the pull)                                        ->  orb_tick()
//   LivingEntity.travelFlying, omnidirectionalAirMover, and what the classes that fly say of their bodies
//   (Kind::air_travel and what follows it)                                    ->  the same, of what flies
//   LivingEntity.aiStep / travel / travelInAir, the jump (jumpFromGround,
//   jumpInLiquid), moveRelative / getInputVector, getFrictionInfluencedSpeed ->  living_begin(), living_move();
//                                                                            with nobody steering: living_tick()
//   WebBlock / HoneyBlock.entityInside, SlimeBlock.stepOn                ->  inside the effects
//   Entity.updateFluidInteraction, EntityFluidInteraction.update, applyCurrentsTo, getFallDistanceMultiplier,
//   FlowingFluid.getFlow (world/fluid.*); ItemEntity.setFluidMovement; LivingEntity.travelInFluid,
//   travelInWater, travelInLava, getFluidFallingAdjustedMovement, jumpOutOfFluid, and
//   travelInWater of the classes that have their own (Kind::water_travel), Squid.travel (Kind::drifts)   ->  in a fluid
//   ThrowableProjectile.tick, AbstractArrow.tick (how they move), Projectile.shoot, shootFromRotation,
//   updateRotation, onAboveBubbleColumn / onInsideBubbleColumn, ProjectileDeflection.REVERSE   ->  what flies
//
// The functions here are pure: a Motion (position and velocity, which the entity table holds
// in its columns), a Body (everything else Entity keeps about how it moves) and the blocks.
// No entity table, no packets, no clock - server/entities/physics.cpp is the caller - so they run in a
// unit test against recordings of a vanilla server (tools/vanilla/physics_probe.py), and what
// comes out is compared bit for bit. To keep that true: no -ffast-math (the build has it off),
// no reordering of an expression, and where vanilla computes in float, float here. Things that
// look redundant are vanilla's and observable in the bits: `v + 0.0` (Vec3.add turns -0 into 0),
// two multiplications where one would do.
//
// In a fluid: every tick an entity looks at the cells its box is in (but a falling block, which
// never does), and what it finds - how high water and lava stand over its feet - decides how its
// tick goes on: an item floats up, a living entity sinks slowly, both are carried by the current.
// A section without fluid costs none of that: World::wet says so before a cell is read.
//
// What is NOT here:
//   * what a mob wants: the input a tick moves it by is handed in (Steer - src/ai and the game write it);
//     and of what swims, whether it is after somebody (Body::keeps_up, wants_to_swim);
//   * health: what a tick did to something that has it - it came down from a height, its head is
//     in a wall, its eyes are under water, it stands on what burns or in what pricks, it is below
//     the world - is said (Body::hurts, Body::landed), and no more: its keeper takes it from there;
//   * the sounds of movement: that a step or a stroke in water is due, and on what block, is said here
//     (Body::heard), and its keeper plays it (Game::play_step); so are the game events of a move (Body::happened,
//     Body::step_from), which its keeper posts. The honey block's slide - its sound, its particles - is not said;
//   * who is a wall itself (Entity.canBeCollidedWith: a shulker, a boat): the game says where one is (World::walls_in);
//   * pistons, climbing a ladder or a vine, of a mob (LivingEntity.onClimbable by the block it is in: a
//     player's is here, and a spider's own, by what it ran into);
//   * a mind: living_tick() is LivingEntity.travel with no input, living_move() with the input it is
//     handed. Types that move in a way of their own (gen_physics.OWN_MOVEMENT: what swims or flops) are not moved.
#pragma once

#include <array>
#include <limits>
#include <span>

#include "world/collide.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace phys {

// What physics has to know about the kind of entity it moves: EntityType, and what its class overrides.
struct Kind {
    float width, height;  // EntityDimensions
    float max_up_step;    // Entity.maxUpStep(): 0 for what is not alive
    double gravity;       // Entity.getDefaultGravity()
    float below_offset;   // getBlockPosBelowThatAffectsMyMovement: 0.500001 below the feet, an item 0.999999
    bool living;          // a LivingEntity
    // ---- in a fluid (gen::physics::kEntity has them by type)
    bool pushed_by_fluid = true;   // Entity.isPushedByFluid(): a current carries it
    u8 water_travel = 0;           // gen::physics::kWater*: LivingEntity.travelInWater, or its class's own
    float water_slow_down = 0.8f;  // LivingEntity.getWaterSlowDown()
    // Of one that glides (kWaterGlide), or swims (kWaterSwims: a drowned): what pushes it on by its input ("moveRelative(0.01f,
    // input)"; 0: its own speed), and what it sinks by behind that while nothing keeps it up (Body::keeps_up).
    float water_push = 0.0f;
    double water_sink = 0.0;
    // A Squid: "travel(input) { move(MoverType.SELF, getDeltaMovement()); }", in water and out of it.
    bool drifts = false;
    // What it breathes with (gen::damage::kGills*): of what breathes water alone a tick says that it is out of it (kDry).
    u8 gills = 0;
    double jump_threshold = 0.0;   // Entity.getFluidJumpThreshold(): a fluid no deeper than this is shallow
    bool shallow_to_eyes = false;  // ...as high as its eyes are (a Breeze)
    // What its MoveControl adds to its vertical velocity every tick, whatever it wants:
    double control_in_water = 0.0;    // ...while it is in water (a frog: up)
    double control_off_ground = 0.0;  // ...while it is not on the ground (a drowned: down)
    // What its class's aiStep, behind LivingEntity's, leaves of the speed it falls with (a chicken: 0.6 - it flutters).
    double fall_kept = 1.0;
    // ...and what it leaves at its head, before LivingEntity's (a blaze: 0.6 - of the fall its last tick left).
    double fall_kept_first = 1.0;
    // A Spider: Body::climbs is its onClimbable (LivingEntity's asks the block, of which nothing is ported), and
    // a cobweb does not hold it (Spider.makeStuckInBlock).
    bool wall_climber = false;
    // A Frostbite: powder snow does not hold it (Frostbite.makeStuckInBlock).
    bool free_in_snow = false;
    // A Shulker: it has no velocity at all ("getDeltaMovement() { return Vec3.ZERO; }"), and is where it is put.
    bool never_moves = false;
    // A Strider: lava is a floor to it (LivingEntity.canStandOnFluid: world::Who::lava), it goes on it as on the ground, and in
    // it no fall counts (Strider.checkFallDamage).
    bool lava_walker = false;
    // (The game's to set.) It carries somebody, and is of #can_float_while_ridden - a horse, a camel: a fluid that is deep enough
    // bears it (LivingEntity.floatInLiquidWhileRidden).
    bool floats_ridden = false;
    // (The game's to set.) Who sits on it is a mob that it goes by ("hasControllingPassenger()"): it gets out of a fluid at a
    // wall without a jump of its own (jumpOutOfFluid).
    bool driven = false;
    // ---- what its attributes say, as getAttributeValue answers (AttributeValues): a living
    // entity's own. What is not alive has none, and is moved as by these - which are the values
    // that change nothing.
    double friction_modifier = 1.0;    // computeModifiedFriction, of the block it stands on
    double air_drag_modifier = 1.0;    // ...and of the air's 0.91 and 0.98
    double bounciness = 0.0;           // Entity.getEntityBounciness()
    double water_efficiency = 0.0;     // travelInWater: how little water slows it
    double movement_efficiency = 0.0;  // getBlockSpeedFactor: how little a block's speed factor counts
    double burning_time = 1.0;         // LivingEntity.igniteForTicks: how long a fire that is lit lasts
    float jump_strength = 0.42f;       // LivingEntity.getJumpPower: "(float) getAttributeValue(JUMP_STRENGTH)"
    // ---- what a tick asks about its head and its skin (a living entity's)
    float eye_height = 0.0f;        // EntityDimensions.eyeHeight: where its eyes are over its feet
    bool pricked_by_bushes = true;  // SweetBerryBushBlock.entityInside: all that lives but a fox and a bee
    // Entity.isSteppingCarefully / isSuppressingBounce / isDiscrete / isDescending: it sneaks (a player's alone)
    bool carefully = false;
    // isSteppingCarefully alone, of a mob that stalks (Cat's: "isCrouching() || super.isSteppingCarefully()"): what a block does
    // to who stands on it, it does not do to it - and all else of one that sneaks is not so of it.
    bool steps_lightly = false;
    // A ServerPlayer: a fire has to count its twenty ticks of immunity up before it lights it
    // (Player.getFireImmuneTicks), and adds to one that burns already (BaseFireBlock.fireIgnite).
    bool player = false;
    // ...and how that player goes: what is heard of it, and what its own travel (OwnWay) does (Game::player_kind) - the first two
    // of a mob, too, that is ever one of them (ClassHooks::goes).
    bool sprints = false;    // Entity.isSprinting()
    bool crouches = false;   // Entity.isCrouching(): its pose, which follows the key by a tick
    bool swims = false;      // Player.isSwimming(): it has strokes, and no steps
    bool flies = false;      // Abilities.flying
    bool backs_off = false;  // ...and in that travel, while it sneaks: over no edge (Player.maybeBackOffFromEdge)
    // What a player sits on and steers, as its client's word moves it (Entity.isLocalInstanceAuthoritative: not the server's):
    // the ground under it, how far it has fallen and what it bounces off are the client's to say (steered_moved).
    bool steered = false;
    // ---- who it is to powder snow (PowderSnowBlock.getCollisionShape)
    bool eyes = false;           // its tick asks whether its eyes are in water without its being alive (an orb's)
    bool falling_block = false;  // a FallingBlockEntity: the snow is a block to it
    u16 type = 0;                // ...of what lives: of #powder_snow_walkable_mobs or not (walks_on_snow)
    // AbstractMinecart.getBlockSpeedFactor: with a rail where it is, nothing slows it.
    bool on_wheels = false;
    bool on_rails = false;  // AbstractMinecart.isOnRails(): it takes its steps there without standing on anything
    // ---- what a column of bubbles does to it (Entity.onAboveBubbleColumn / onInsideBubbleColumn)
    u8 bubbles = 0;  // kBubbles*
    // ---- what is ridden and does not live
    float air_drag = 0.98f;  // Entity.getAirDrag(): what a bounce loses of it (restituteMovementAfterCollisions)
    bool boat = false;       // AbstractBoat.checkFallDamage: it lands, and that is all (Entity's asks the block it lands on)
    // ---- what is heard of it as it moves (gen::steps::kRows has them by type)
    bool steps = false;        // Entity.getMovementEmission().emitsAnything(): else nothing below is counted (nor of who sneaks)
    u8 flaps = 0;              // gen::physics::kFlaps*: when its wings are told of, in the air (isFlapping, onFlap)
    bool lands = true;         // Entity.checkFallDamage: else its class's is empty (a bat, a ghast), and no ground is told of it
    float step_length = 0.0f;  // Entity.nextStep: moveDist and this - and 0 is Entity's own, the next whole number
    // ---- of an AbstractHurtingProjectile: what the air, and what water, leaves it of its velocity a tick (getInertia,
    // getLiquidInertia)
    float inertia = 0.95f, liquid_inertia = 0.8f;
    // How far under where it is its box begins (AbstractWindCharge.makeBoundingBox): of all else, there.
    double box_down = 0.0;
    // ---- of what flies (gen::physics::kFlight has them by type; docs/conventions/physics.md, "What flies")
    u8 air_travel = 0;       // gen::physics::kAir*: LivingEntity.travel, or travelFlying in its place - no gravity, no drag of a
                             // fluid's own, nothing it climbs -, and by which speed
    float air_speed = 0.0f;  // ...where that is a number of its own
    bool all_ways = false;   // omnidirectionalAirMover(): the air holds it back up and down as it does sideways
    bool grips = false;  // LivingEntity.onClimbable is its own: Body::climbs says whether it holds on to something (climbs_at)
    bool never_held = false;    // a WitherBoss: "makeStuckInBlock() {}" - no web, no bush and no powder snow slows it
    bool passes_walls = false;  // a Vex: without physics for the length of its tick - but blocks act on it (isAffectedByBlocks)
    double liquid_jump = 0.0;   // jumpInLiquid: what it adds in a fluid (a bee's 0.01), where that is not a Mob's
    double tick_keeps = 1.0;    // what the tail of its tick leaves of how fast it goes up or down (a bat's 0.6: Body::hangs)
    // ---- of what hops (the game's to set, by its size: ClassHooks::body)
    bool hops = false;  // AbstractCubeMob.jumpFromGround: a jump is as fast as its power, however weak that is or fast it rose
    float hop_more = 0.0f;   // ...and MagmaCube's, which has so much on top of its power: "(float) getSize() * 0.1f"
    double lava_leap = 0.0;  // MagmaCube.jumpInLiquid, in lava: as fast as this, whatever it was - 0: as a Mob's
    // ---- a sulfur cube with a block in it that floats (SulfurCube.travelInFluid): a fluid that is deeper than its threshold
    // bears it, by as much as it is deeper - and bobs it up and down with its ticks ("vibeAmount").
    bool buoyant = false;
    float bobs = 0.0f;
};
// mob.is(EntityTypeTags.POWDER_SNOW_WALKABLE_MOBS): asked where it counts, for a data pack may change it, and a Kind is made
// once.
ALWAYS_INLINE bool walks_on_snow(const Kind& k) {
    return k.living && proto::gen::tag::has(proto::gen::physics::kSnowWalkers, k.type);
}
// AbstractWindCharge.makeBoundingBox: "position.y - 0.15000000596046448" ((double) 0.15f)
inline constexpr double kWindChargeDown = 0.15000000596046448;
// Kind::bubbles. Entity's own: thrown up or pulled under, as fast as 1.8 and 0.9 where air is above the column
// and 0.7 and 0.3 inside it. Projectile's: the same push with no end to it. An arrow in the ground: none. A boat's: inside it as
// Entity's, and over it nothing but that it is there (AbstractBoat.onAboveBubbleColumn: Body::over_bubbles).
inline constexpr u8 kBubblesEntity = 0, kBubblesShot = 1, kBubblesNone = 2, kBubblesBoat = 3;
inline constexpr Kind kItem{0.25f, 0.25f, 0.0f, 0.04, 0.999999f, false};  // EntityTypes.ITEM, ItemEntity
inline constexpr Kind kTnt{0.98f, 0.98f, 0.0f, 0.04, 0.500001f, false};   // EntityTypes.TNT, PrimedTnt
inline constexpr Kind kFallingBlock = [] {                                // EntityTypes.FALLING_BLOCK, FallingBlockEntity
    Kind k{0.98f, 0.98f, 0.0f, 0.04, 0.500001f, false};
    k.falling_block = true;
    return k;
}();
inline constexpr Kind kOrb = [] {  // EntityTypes.EXPERIENCE_ORB, ExperienceOrb: gravity 0.03, and eyes (0.85 of its height)
    Kind k{0.5f, 0.5f, 0.0f, 0.03, 0.999999f, false};
    k.eye_height = 0.425f;
    k.eyes = true;
    return k;
}();
// EntityTypes.END_CRYSTAL, EndCrystal: it goes nowhere by itself; a piston or a lid moves it (Game::move_entity).
inline constexpr Kind kCrystal{2.0f, 2.0f, 0.0f, 0.0, 0.500001f, false};
// Every boat and raft, every cart (EntityTypes, AbstractBoat and AbstractMinecart.getDefaultGravity - of a cart in water it is
// 0.005, which its tick sees to). Neither is heard as it moves; what listens hears a step (getMovementEmission: EVENTS).
inline constexpr Kind kBoat = [] {
    Kind k{1.375f, 0.5625f, 0.0f, 0.04, 0.500001f, false};
    k.eye_height = 0.5625f;
    k.eyes = true;      // (canAddPassenger: nobody gets in while they are under water)
    k.air_drag = 1.0f;  // AbstractBoat.getAirDrag
    k.bubbles = kBubblesBoat;
    k.boat = true;
    k.steps = true;  // AbstractBoat.getMovementEmission: EVENTS - told of, and never heard (gen::steps::kRows)
    return k;
}();
inline constexpr Kind kMinecart = [] {
    Kind k{0.98f, 0.7f, 0.0f, 0.04, 0.500001f, false};
    k.eye_height = 0.595f;
    k.air_drag = 0.95f;  // AbstractMinecart.getAirDrag
    k.steps = true;      // AbstractMinecart.getMovementEmission: EVENTS, as a boat's
    return k;
}();
// What flies. EntityTypes.SNOWBALL, EGG (ThrowableProjectile: gravity 0.03) -
inline constexpr Kind kThrown = [] {
    Kind k{0.25f, 0.25f, 0.0f, 0.03, 0.500001f, false};
    k.bubbles = kBubblesShot;
    return k;
}();
// ...ENDER_PEARL, the same but in a column of bubbles: ThrownEnderpearl has Entity's way with one back -
inline constexpr Kind kPearl{0.25f, 0.25f, 0.0f, 0.03, 0.500001f, false};
// ...SPLASH_POTION, LINGERING_POTION (AbstractThrownPotion.getDefaultGravity: 0.05), EXPERIENCE_BOTTLE
// (ThrownExperienceBottle's: 0.07) -
inline constexpr Kind kPotion = [] {
    Kind k = kThrown;
    k.gravity = 0.05;
    return k;
}();
inline constexpr Kind kExperienceBottle = [] {
    Kind k = kThrown;
    k.gravity = 0.07;
    return k;
}();
// ...SMALL_FIREBALL (AbstractHurtingProjectile: no gravity - its tick has none - and Projectile's way with a column of
// bubbles) -
inline constexpr Kind kHurting = [] {
    Kind k{0.3125f, 0.3125f, 0.0f, 0.0, 0.500001f, false};
    k.bubbles = kBubblesShot;
    return k;
}();
// ...FIREWORK_ROCKET (FireworkRocketEntity: it has no gravity, and is the one of them that moves as other entities do -
// Entity.move, with what stops it and what is heard of it) -
inline constexpr Kind kRocket = [] {
    Kind k{0.25f, 0.25f, 0.0f, 0.0, 0.500001f, false};
    k.bubbles = kBubblesShot;
    k.steps = true;
    return k;
}();
// ...FISHING_BOBBER (FishingHook.getDefaultGravity: "0.029999999329447746", a float's 0.03): it moves as other entities do,
// and nothing is heard of it (getMovementEmission: NONE) -
inline constexpr Kind kHook = [] {
    Kind k{0.25f, 0.25f, 0.0f, 0.029999999329447746, 0.500001f, false};
    k.bubbles = kBubblesShot;
    return k;
}();
inline constexpr Kind kDragonFireball = [] {  // DRAGON_FIREBALL: the same, a block wide
    Kind k = kHurting;
    k.width = k.height = 1.0f;
    return k;
}();
inline constexpr Kind kBlueSkull = [] {  // WITHER_SKULL is as a small fireball; a blue one is slower (WitherSkull.getInertia)
    Kind k = kHurting;
    k.inertia = 0.73f;
    return k;
}();
// ...WIND_CHARGE, BREEZE_WIND_CHARGE (AbstractWindCharge: a small fireball's size, about its middle and not over its feet, and
// as fast in the end as in the beginning: its getInertia is 1, and its getLiquidInertia that).
inline constexpr Kind kWindCharge = [] {
    Kind k = kHurting;
    k.inertia = k.liquid_inertia = 1.0f;
    k.box_down = kWindChargeDown;
    return k;
}();
// ...ARROW, SPECTRAL_ARROW (AbstractArrow: gravity 0.05) - and one that is in the ground, which no current
// carries (isPushedByFluid) and no column of bubbles moves.
inline constexpr Kind kArrow = [] {
    Kind k{0.5f, 0.5f, 0.0f, 0.05, 0.500001f, false};
    k.bubbles = kBubblesShot;
    return k;
}();
inline constexpr Kind kArrowInGround = [] {
    Kind k = kArrow;
    k.pushed_by_fluid = false;
    k.bubbles = kBubblesNone;
    return k;
}();
// Projectile.getTrajectoryCorrectionFactor: "getGravity() * 4.0" - how much higher a mob aims for each block that its target is
// off, of one that has its weight.
constexpr double correction_of(const Kind& flies) { return flies.gravity * 4.0; }
// A living entity of some size (EntityType) with the default attributes of its type.
// What has a tick and goes nowhere (AREA_EFFECT_CLOUD: "noPhysics = true", and no move of its own): resize() says how wide it is.
// A current does not push it here, as it does in vanilla: the push goes into a velocity that takes it nowhere and that no client
// is told - `/data get` alone shows it -, and which way every cell of a pool runs is most of what a cloud in one costs: of a
// thousand, six blocks wide in still water, the water was 8 ms a tick with it and is 2 without. Whether it is in water - which
// puts out its fire - it is asked all the same.
inline constexpr Kind kCloud = [] {
    Kind k{6.0f, 0.5f, 0.0f, 0.0, 0.500001f, false};
    k.pushed_by_fluid = false;
    return k;
}();
inline constexpr Kind kItemSpawner{0.25f, 0.25f, 0.0f, 0.0, 0.500001f, false};  // ...and OMINOUS_ITEM_SPAWNER
// ...and EVOKER_FANGS (server/mobs/evoker_fangs.cpp). That no current pushes them is ours, as with a cloud: they do not override
// isPushedByFluid, but a velocity takes them nowhere, and `/data get` alone would show it.
inline constexpr Kind kFangs = [] {
    Kind k{0.5f, 0.8f, 0.0f, 0.0, 0.500001f, false};
    k.pushed_by_fluid = false;
    return k;
}();
constexpr Kind living_kind(float width, float height, float step_height, double gravity) {
    return {width, height, step_height, gravity, 0.500001f, true};
}
// The attributes a tick of a living entity reads (LivingEntity.getAttributeValue, in travel, in
// Entity.move and in what they call), as plain numbers: whose they are is not physics' business.
struct AttributeValues {
    double gravity;                              // GRAVITY: getDefaultGravity
    double step_height;                          // STEP_HEIGHT: maxUpStep
    double friction_modifier;                    // FRICTION_MODIFIER
    double air_drag_modifier;                    // AIR_DRAG_MODIFIER
    double bounciness;                           // BOUNCINESS
    double water_movement_efficiency;            // WATER_MOVEMENT_EFFICIENCY
    double movement_efficiency;                  // MOVEMENT_EFFICIENCY
    double burning_time;                         // BURNING_TIME
    double jump_strength = 0.41999998688697815;  // JUMP_STRENGTH (what steers reads it: Steer)
    double flying_speed = 0.0;                   // FLYING_SPEED, of what travels by it (Kind::air_travel); 0 where it has none
    bool operator==(const AttributeValues&) const = default;
};
// ...of an entity type as it is made (DefaultAttributes).
AttributeValues default_attributes(u32 type);
// A living entity of a type (gen::entity_type) - its size, how its class moves in a fluid - with
// these attributes: its own, where they are not its type's.
Kind living_kind(u32 type, const AttributeValues& values);
// ...and with its type's: made once, for every tick of every entity that is what its type is.
const Kind& living_kind(u32 type);
// Entity.getFluidJumpThreshold: "(double) getEyeHeight() < 0.4 ? 0.0 : 0.4" - to what has its eyes lower than that, no
// fluid is shallow. `to_eyes` (gen::physics::EntityPhysics::shallow_to_eyes): a Breeze's, "(double) getEyeHeight()". (A
// SulfurCube's, a fifth of its height, its class says behind `resize`: ClassHooks::body.)
constexpr double fluid_jump_threshold(float eye_height, bool to_eyes = false) {
    const double eyes = static_cast<double>(eye_height);
    return to_eyes ? eyes : eyes < 0.4 ? 0.0 : 0.4;
}
// The body of one that is of another size now than its type is - it is young, it lies, it is open (Entity.refreshDimensions):
// its box, its eyes, and what goes by where those are.
constexpr void resize(Kind& k, float width, float height, float eye_height) {
    k.width = width, k.height = height, k.eye_height = eye_height;
    k.jump_threshold = fluid_jump_threshold(eye_height, k.shallow_to_eyes);
}

// Position and velocity: Entity.position and deltaMovement. Loaded from the entity table's
// columns before a tick and stored back after it.
struct Motion {
    double pos[3];
    double vel[3];
};

inline constexpr u8 kSplashedBefore = 1, kSplashedAfter = 2;  // Body::splashed
inline constexpr u8 kHeardStep = 1, kHeardSwim = 2;           // Body::heard
inline constexpr u8 kHeardWade = 3;                           // ...and a player's step in water, which is a stroke as well
inline constexpr u8 kHeardNothing = 4;                        // ...and a step that is told of (Body::step_from) and not heard
// Body::happened: what a move did that is a game event, for its keeper to post (Game::tell_move) and take.
inline constexpr u8 kHitGround = 1;  // GameEvent.HIT_GROUND: it had fallen, and came down (on fell_on)
inline constexpr u8 kBounced = 2;    // GameEvent.BOUNCE
inline constexpr u8 kFlapped = 4;    // GameEvent.FLAP
// Body::hurts: what a tick found that hurts something alive, each once a tick.
inline constexpr u8 kHurtInWall = 1;      // Entity.isInWall: its eyes are inside a block that suffocates
inline constexpr u8 kHurtBelowWorld = 2;  // Entity.checkBelowWorld: more than 64 blocks under the lowest
inline constexpr u8 kHurtHotFloor = 4;    // MagmaBlock.stepOn: it stands on one, and not carefully
inline constexpr u8 kHurtCactus = 8;      // CactusBlock.entityInside
inline constexpr u8 kHurtBerries = 16;    // SweetBerryBushBlock.entityInside: it moved in a bush that has grown
inline constexpr u8 kInWitherRose = 64;   // (no hurt by itself) WitherRoseBlock.entityInside: its keeper gives it the effect
inline constexpr u8 kEyesInWater = 32;  // (no hurt by itself) LivingEntity.baseTick found its eyes in water: it holds its breath
inline constexpr u8 kDry =
    128;  // (no hurt by itself) its base tick found one that breathes water in none (Kind::gills): it gasps

// One leg of what an entity moved in a tick (Entity.Movement), kept for the blocks it passed through.
struct Movement {
    double from[3], to[3];
    bool ordered;  // axisDependentOriginalMovement is present: the leg is walked axis by axis...
    bool z_first;  // ...y first, then z before x (else x before z): Direction.axisStepOrder of what was asked for
};

// What else Entity keeps about how it moves. What every tick reads is in the first cache
// line, what a tick that moves writes in the second; the third is next to never touched.
struct Body {
    double fall_distance = 0;     // Entity.fallDistance
    double stuck[3] = {0, 0, 0};  // Entity.stuckSpeedMultiplier (a cobweb)
    i32 support[3] = {0, 0, 0};   // Entity.mainSupportingBlockPos...
    bool has_support = false;     // ...if present
    bool on_ground_no_blocks = false;
    bool on_ground = false;  // Entity.onGround()
    bool horizontal_collision = false, vertical_collision = false, vertical_collision_below = false;
    bool no_physics = false;  // Entity.noPhysics: an item inside a block, an armor stand without gravity, a spectator, a trident
                              // on its way back
    bool no_gravity = false;  // Entity.isNoGravity()
    // What its effects say of how it moves, as they are when this tick moves it (a living entity's;
    // set by whoever keeps the effects: entity::moving_after_tick). Levitation as its level - the
    // amplifier and one - and 0 for none.
    u16 levitation = 0;
    bool slow_falling = false, dolphins_grace = false, weaving = false;
    u16 jump_boost = 0;       // ...and jump boost likewise: LivingEntity.getJumpBoostPower is a tenth of a block a tick a level
    bool needs_sync = false;  // Entity.needsSync: set here; whoever tells the viewers takes it
    bool sync_position = false;  // Entity.syncPosition (a bounce): the same
    // ---- in a fluid: EntityFluidInteraction as of the entity's last look around it. (By the fluid, as isInWater and isInLava
    // ask: "isInFluid(FluidIds.WATER)". Who asks by a tag asks fluid_height_of, eyes_in_fluid.)
    bool in_water = false;       // isInWater()
    bool touched_water = false;  // ...and water that a block it has passed through since holds (Tracker.touchedWhileMoving)
    bool first_tick = true;      // Entity.firstTick: until its first base tick is over (never, for what has none: TNT)
    // Entity.doWaterSplashEffect ran this tick - set here; whoever makes the sound takes it - and
    // when: kSplashedBefore it moved (where the tick began), kSplashedAfter. With the sound's
    // volume, which is made of the velocity it had at that moment.
    u8 splashed = 0;
    // Entity.applyMovementEmissionAndPlaySound: a step was due as it moved (Entity.walkingStepSound, on step_on) or a
    // stroke in water (waterSwimSound, as loud as swim_volume) - set here; whoever makes the sound takes it.
    u8 heard = 0;
    u8 happened = 0;  // k*: a game event each, set here; whoever posts them takes it
    // Entity.resetFallDistance ran - set here, but for a fall that `landed` ends: the keeper of a player takes it
    // (ServerPlayer.resetFallDistance), nobody else asks
    bool fall_over = false;
    float splash_volume = 0;
    double water_height = 0;  // Tracker.height: how far over its feet water stands
    double lava_height = 0;   // ...and lava. isInLava() is "this is not nothing"
    float move_dist = 0;      // Entity.moveDist: six tenths of the way it went, over the ground or up a ladder...
    float next_step = 1;      // Entity.nextStep: ...and how far it is when a step is due
    // ---- fire: lit by the lava it is in, put out by water. What burning does to something that
    // has health is its keeper's business (an item's health is the game's): told below.
    i32 fire_ticks = 0;         // Entity.remainingFireTicks
    bool fire_immune = false;   // Entity.fireImmune(): its type's - an item's also its stack's
    bool charged = false;       // (the game's to set) Blaze.isOnFire: "isCharged()", whatever its fire is
    bool shows_fire = false;    // Entity.setSharedFlagOnFire, as its last base tick set it: what its viewers see
    bool burned = false;        // set here, as the next two: a tick of burning that hurts by one (Entity.baseTick)
    bool extinguished = false;  // its fire went out in a block (the hiss: playEntityOnFireExtinguishedSound)
    u16 lava_hurts = 0;         // Entity.lavaHurt: once for each cell of lava it was found in this tick
    // BaseFireBlock.entityInside: it was in so many blocks of fire this tick, each of which burns it behind
    // lighting it - by a point, or by two where the bit of soul_fire is set (soul fire). In the order
    // they were met; the first sixteen.
    static constexpr u32 kMaxFireHurts = 16;
    u8 fire_hurts = 0;
    u16 soul_fire = 0;
    // ---- what else a tick does to what has health (a living entity's), said likewise.
    u8 hurts = 0;                // kHurt*
    bool eyes_in_water = false;  // Tracker.eyesInside: its eyes were in water when it last looked (isUnderWater)
    bool eyes_in_lava = false;   // ...in lava
    // (The game's to set.) Spider.isClimbing: it ran into something as its last tick moved it; a player's, and of what flies
    // by itself (gen::physics::Flight::grips): LivingEntity.onClimbable, by the block it is in.
    bool climbs = false;
    // (The game's to set, behind the thought.) Of one that sinks (Kind::water_sink): it is after somebody ("getTarget() !=
    // null"), or its class says that it does not (Guardian.isMoving) - and of a turtle that goes home, that it does not within
    // twenty blocks of there, which is asked where its move ends ("homePos.closerToCenterThan(position(), 20.0)").
    bool keeps_up = false;
    bool has_berth = false;
    i32 berth[3] = {0, 0, 0};
    // (The game's to set, before the tick and behind the thought.) Drowned.wantsToSwim() of one that has its AI: under water it
    // swims then (kWaterSwims), and no current carries it.
    bool wants_to_swim = false;
    bool crouches = false;          // Entity.isCrouching, of a mob that has no pose for it: a fox that stalks (the game's to set)
    bool swimming = false;          // Entity.isSwimming, of a mob: set by its base tick, for its viewers too
    bool stroked = false;           // it has been moved by its own thought in this tick (phys::stroke)
    bool flap_due = false;          // (the game's to set, of Kind::flaps by the count of its ticks) this is one of those
    bool hangs = false;             // Bat.isResting: it hangs from the block over it, and goes nowhere (the game's to set)
    bool holds_still = false;       // Camel.refuseToMove: it lies, or is on its way down or up (the game's to set)
    bool discard_friction = false;  // LivingEntity.discardFriction: a long jump keeps the speed it has (the game's to set)
    bool in_powder_snow = false;    // Entity.isInPowderSnow, as this tick's blocks left it
    bool was_in_powder_snow = false;  // Entity.wasInPowderSnow: as the tick before left it
    bool leather_boots =
        false;  // set by its keeper: it wears leather boots, and walks on powder snow (canEntityWalkOnPowderSnow)
    // How many cactuses it was in (kHurtCactus): what has no cooldown is hurt by each (a boat).
    u8 cacti = 0;
    // AbstractBoat.isAboveBubbleColumn, and bubbleColumnDirectionIsDown: 1 it is over a column that rises, 2 one that pulls
    // down - by the last cell of one it met (set here; its keeper takes it: Kind::bubbles, of a boat).
    u8 over_bubbles = 0;
    u8 bubble_cells = 0;  // ...and how many cells of one it met (each may splash: taken likewise)
    // What powder snow and what lights a fire said of its frost, for its keeper to take (set here):
    u8 freezes = 0;        // InsideBlockEffectType.FREEZE, so many times this tick: a tick of frost each, if it can freeze
    bool ignited = false;  // Entity.igniteForTicks ran, or it was in a cauldron of lava: clearFreeze()
    // PowderSnowBlock.entityInside: it was on fire in so many - the blocks at melt_at are to go; LayeredCauldronBlock's: on fire
    // in a cauldron of water or snow - the one at melt_at loses a level. The first four: Scratch::melt_past has the rest.
    // (Game::melt_all takes them.)
    static constexpr u32 kMaxMelts = 4;
    u8 melted = 0;
    i32 melt_at[kMaxMelts][3] = {};
    bool stepped = false;  // Block.stepOn of a block that is told (redstone ore): it stands on the one at stepped_at
    i32 stepped_at[3] = {0, 0, 0};
    // Of what is `heard`: Entity.getOnPosLegacy, the block a fifth of one below its feet, and what is there.
    world::BlockState step_on = 0;
    i32 step_at[3] = {0, 0, 0};
    float swim_volume = 0;
    // ...and what GameEvent.STEP names with it: the state of Entity.getOnPos, a hair below its feet - of a carpet, the carpet;
    // kNoStep where the step is not told of.
    static constexpr world::BlockState kNoStep = 0xFFFF;
    world::BlockState step_from = kNoStep;
    world::BlockState fell_on = 0;  // kHitGround: the state of its mainSupportingBlockPos, or of the block under it
    float fly_dist = 0, next_flap = 1, flap_speed = 0;  // Entity.flyDist, Chicken.nextFlap and flapSpeed (of a chicken alone)
    // BlockBehaviour.entityInside of a block that is told (a pressure plate, a tripwire): it was in the blocks at
    // told_at this tick - the first four of them: Scratch::told_past has the rest - which its keeper tells (and takes: told is 0
    // again).
    static constexpr u32 kMaxTold = 4;
    u8 told = 0;
    i32 told_at[kMaxTold][3] = {};
    // Entity.checkFallDamage: it came down this tick - Block.fallOn is to be run for the state
    // it came down on, with how far it had fallen.
    bool report_landing = false;  // of what is not alive: its keeper asks to be told (a falling block that hurts)
    bool landed = false;
    world::BlockState landed_on = 0;
    i32 landed_at[3] = {0, 0, 0};  // ...and where that block is (FarmlandBlock.fallOn makes dirt of it)
    double landed_distance = 0;
    // ...and how far it had fallen the first time, of what comes down twice before anybody has asked: a cart, in every tick that
    // it comes down in (cart_run), and what a piston set down before its own tick.
    double landed_before = 0;
    // How far up or down it was taken by moves that `last` has no more room for, and that applyEffectsFromBlocks has not counted
    // yet: a lid's, before its own tick moved it. (A piston's is counted as it is made, and leaves nothing: Game::move_entity.)
    double went_before = 0;
    // Entity.movementThisTick and finalMovementsThisTick. Vanilla keeps two lists; the first
    // only ever holds what move() recorded this tick and is emptied into the second before
    // anything reads either, so one array does: `moves` says that last[0] is this tick's and
    // not yet final, `finals` how many of `last` are the final movements.
    // (Four: a dolphin that goes up for air beside a boat and a nautilus that are both steered is moved by three goals, and then
    // by its tick.)
    static constexpr u32 kMaxMoves = 4;
    u8 moves = 0;
    u8 finals = 0;
    Movement last[kMaxMoves];
};

struct Scratch {  // reused between calls: no allocation once it has grown
    world::CollideScratch collide;
    std::vector<world::Aabb> walls;  // what World::walls_in found
    std::vector<u64> along, told;    // block positions: seen on one leg of a movement, told this tick that an entity is in them
    // Of the last body the blocks did something to, those it has to tell its keeper of beyond the four Body::told_at has room
    // for: a boat may be in nine lily pads. (Read at once: the next body's are written over them.)
    std::vector<std::array<i32, 3>> told_past;
    // ...and where the walk that came upon the last of those ended. (A gateway's event goes there in vanilla, and not to the
    // gateway: Game::trigger_cooldown. Read at once as well.)
    std::array<i32, 3> walk_ends{};
    // ...and what one that burns melts beyond the four Body::melt_at has room for: a horse stands in more. Whose they are is
    // said, for they are read a little later.
    std::vector<std::array<i32, 3>> melt_past;
    const Body* melts_of = nullptr;
    std::vector<std::array<i32, 3>> passed;  // cells_passed's answer
    std::vector<world::BlockState> entered;  // World::names_entered's
};
struct World {
    const world::Dimension& blocks;
    Scratch& scratch;
    // Set by each tick for its own length: what the sections hold where the entity is and
    // where this tick can take it (Dimension::holds) - asked once, for every query of the
    // tick - and whether that is nothing but air: then no block is read at all. (Bench
    // "physics", i5-9300H, ns a tick: an item falling through open air 138 -> 65; and asking
    // once rather than in each of a tick's three or four queries, each a chunk lookup and a
    // cache line of the chunk: an item on the ground 185 -> 156, one thrown 268 -> 228.)
    u32 near = world::kAskSections;
    bool open = false;
    // ...and whether the world border may be anything to it in this tick (look_around): a wall that is not of blocks. Where it
    // is, nothing is open. Nobody has looked: it may.
    bool edge = true;
    // ...and whether there is fluid in them at all (LevelChunkSection.hasFluid: what vanilla asks
    // too before it looks at a cell - EntityFluidInteraction.hasFluidAndLoaded).
    bool wet = true;
    // Entity.updateFluidInteraction: how hard a current of lava pulls - the dimension's
    // (EnvironmentAttributes.FAST_LAVA: 0.007 there).
    double lava_flow_scale = 0.0023333333333333335;
    // Entity.getFluidInteractionBox, of who sits in a boat that is not under water: it is in a fluid only as far as it is above
    // this, the boat's top (AbstractBoat.modifyPassengerFluidInteractionBox), and in none if all of it is lower. No number of a
    // height at all, for everybody else.
    double fluid_from = -std::numeric_limits<double>::infinity();
    // What the level says, where a tick asks it (`level`: whose answers these are). Level.isRainingAt -
    // null while no rain falls anywhere: what burns under an open sky in the rain goes out
    // (Entity.isInRain). And the level's RandomSource.nextInt(bound), which a fire draws from for a
    // player that burns already (BaseFireBlock.fireIgnite) - null: it draws nought.
    bool (*rains_at)(void* level, i32 x, i32 y, i32 z) = nullptr;
    u32 (*random_int)(void* level, u32 bound) = nullptr;
    // LivingEntity.onClimbable, of the block the feet are in: whether it is one to hold on to (a trapdoor over a ladder is the
    // level's to know). Asked where a move has ended, of who grips (Kind::grips). Null: Body::climbs is as it was handed over.
    bool (*climbs_at)(void* level, i32 x, i32 y, i32 z) = nullptr;
    void* level = nullptr;
    // ServerPlayer.isFallDamageResettingPortal, of the nether's: "getGameRules().get(PLAYERS_NETHER_PORTAL_DEFAULT_DELAY) == 0".
    bool nether_portals_break_falls = false;
    // EntityGetter.getEntityCollisions(who moves, area): the box of everybody who is a wall to it (Entity.canBeCollidedWith: a
    // shulker that lives, a boat) and in `area`, put behind what `out` holds. Null where there is nobody of the sort in all
    // the dimension: then a move asks no more than that. `mover` (the game's word for who moves) is no wall to itself.
    void (*walls_in)(void* level, const world::Aabb& area, u32 mover, std::vector<world::Aabb>& out) = nullptr;
    u32 mover = ~0u;
    // ...and whether anything this tick asked found one. What stands on such a wall, or beside it, is not at rest by a tick
    // that left it as it was: nobody would wake it when the wall goes.
    bool walled = false;
    // Entity.checkInsideBlocks: "onInsideBlock(state, ...)", what a ServerPlayer's is beside Entity's
    // (CriteriaTriggers.ENTER_BLOCK; what breaks a fall is asked here: check_inside_leg). Whoever wants to know empties
    // Scratch::entered and sets this: the states of the blocks the body is in are put there, each once. (Of those there are
    // where a block that does something to it, or a fluid, is about at all: where none is, no cell is walked - see
    // apply_block_effects. What an advancement of the jar asks for, water and a gateway of the end, is one of the two. And by
    // its cell: of string, whose getEntityInsideCollisionShape is its own shape, who is over it has "entered" it here.)
    // `names_all`: whatever the block is, as vanilla has it - for whom a data pack asks for one that does nothing.
    bool names_entered = false, names_all = false;
    // AbstractArrow.tickDespawn: for how many ticks in the ground an arrow lasts, where its game says otherwise (arrow_begin).
    i32 arrow_life = 1200;
    // ...and whether it slid down the side of a honey block (HoneyBlock.isSlidingDown): set here, false before.
    bool slid = false;
    // Entity.getKnownMovement, of what a player steers: how far that one's client took it. A berry bush asks, of what a client
    // moves (isClientAuthoritative); of all else how far it went in its tick (null).
    const double* known = nullptr;
};

// Entity.move(MoverType.SELF, delta).
void move(World& w, const Kind& k, Motion& m, Body& b, double dx, double dy, double dz);
// Strider.floatStrider, behind the rest of its tick: in lava it stands on what is a floor to it - or, too deep in it, slows down
// and rises. True: it rises, and is not at rest.
bool float_on_lava(World& w, const Kind& k, Motion& m, Body& b);
// ...and of what a client steers (Kind::steered), behind that: it is where the client says, `went` from where it was, and stands
// there or does not (setOnGroundWithMovement, updateFallDistanceAndCheckFallDamageForClientControlledEntity of
// ServerGamePacketListenerImpl.handleMoveVehicle).
void steered_moved(World& w, const Kind& k, Motion& m, Body& b, const double went[3], bool on_ground);

// What a client says of a place, held against the way the server goes there for itself
// (ServerGamePacketListenerImpl.handleMovePlayer, handleMoveVehicle: player_moved, steered_goes).
struct Checked {
    // (The caller's to say.) Nobody says of it that it moved wrongly: "!player.isCreative() &&
    // !player.isInPostImpulseGraceTime()" is not so. (Nor of who sleeps, watches or is on the way to another dimension: whose
    // packets do not come here, or have no physics.)
    bool excused = false;
    bool wrong = false;     // "moved wrongly!": the server's own move, that way, ended more than a quarter of a block beside it
    bool put_back = false;  // ...and it is where the packet found it. (Not by that alone: see went_astray.)
};
// Entity.move(MoverType.PLAYER, ...) of what a client steers (Kind::steered), the way from `good`, where its word last put it, to
// `to` - `now`, `b`: as that leaves them - and whether the client is believed.
void steered_goes(World& w, const Kind& k, Motion& now, Body& b, const double good[3], const double to[3], Checked& check);
// noBlocksAround: "level.findBlocksIn(entity.getBoundingBox().inflate(0.0625).expandTowards(0.0, -0.55, 0.0)).filterState(isAir)
// .allMatched()", of one that is at `pos`: it hangs in the air. (Where no chunk is loaded nobody knows, and it does not: vanilla
// waits for that chunk.)
bool nothing_around(const World& w, const Kind& k, const double pos[3]);
// getMaximumFlyingTicks: for how many ticks one of that gravity may hang there before its client is put out.
i32 most_ticks_aloft(double gravity);
// CollisionContext.of(entity), of a body that asks for itself what it would be in somewhere (DismountHelper.canDismountTo).
world::Who who_is(const Kind& k, const Motion& m, const Body& b);
// Player.canPlayerFitWithinBlocksAndEntitiesWhen(pose): "level().noCollision(this,
// getDimensions(pose).makeBoundingBox(position()) .deflate(1.0E-7))" - is there room for it where it is, `height` high? By every
// shape as it is to who asks: a scaffold is nothing to who is not above it, a speleothem hangs where BlockState.getOffset puts
// it, and what a piston moves is where that is just now.
bool fits(World& w, const Kind& k, const Motion& m, const Body& b, float height);
// Entity.applyEffectsFromBlocks(): what the blocks it passed through this tick, and the one it
// stands on, do to it - and then, how far it has fallen by that way, and whether it came down
// (updateFallDistanceAndCheckFallDamage: Body::landed). `old_pos`: Entity.oldPosition(), where it was when the tick began.
// `falls`: "isLocalInstanceAuthoritative()" - of what a client moves its fall is that client's to say.
void apply_effects_from_blocks(World& w, const Kind& k, Motion& m, Body& b, const double old_pos[3], bool falls = true);
// Entity.applyEffectsFromBlocks(from, position()): over that way alone; what it was moved by stays for its tick to ask again.
// (...and AbstractBoat's second look, "applyEffectsFromBlocks(List.of(new Movement(oldPosition(), position())), false)":
// `falls` false.)
void apply_effects_over(World& w, const Kind& k, Motion& m, Body& b, const double from[3], bool falls = true);
// Entity.updateFallDistanceAndCheckFallDamage(movementY, onGround(), ...) by itself (a cart's: AbstractMinecart.move).
void fell(World& w, const Kind& k, const Motion& m, Body& b, double movement_y);
// Entity.applyEffectsFromBlocksForLastMovements()
void apply_effects_from_last_movements(World& w, const Kind& k, Motion& m, Body& b);
// The cells that are not air and that its box was in on its way of this tick, once each and in the order applyEffectsFromBlocks
// asks them (BlockState.entityInside) - for a block that minds what is of one class and is told of nobody else (a crop, of a
// ravager): that class's code asks, behind the tick, when Body::last is final.
// (In the scratch: good until physics is next asked for something.)
std::span<const std::array<i32, 3>> cells_passed(World& w, const Kind& k, const Body& b);
// LivingEntity.jumpFromGround by itself, of what jumps for another reason than that its mind wants to (a ravager at a wall, a
// panda that hears another sneeze): up it goes as with any jump, unless it rises faster already - m.vel[1] and
// Body::needs_sync, by which whoever sees it is told. (Of one that sprints, Kind::sprints, a push the way it looks as well:
// `yaw`.) `multiplier`: getJumpPower(multiplier)'s, of who jumps as high as it wants to (a rabbit).
void jump_from_ground(const World& w, const Kind& k, Motion& m, Body& b, float yaw = 0.0f, float multiplier = 1.0f);

enum class Fate : u8 { kStays, kGone };  // kGone: discarded (it fell out of the world)

// ---- a player's body
//
// A player is moved by its client: the server takes the positions it is sent, where they are none too far (too_quick) and its own
// way there meets nothing (player_moved), and what is left for it to do is ask what that did to the body - where it
// landed and from how far, what it stands on and in, whether it burns, breathes, is in a wall.
//
// Vanilla does more, and it is seen and heard. Every tick it lets the body travel by itself (LivingEntity.travel,
// with no input) and then puts it back where the client had it (ServerGamePacketListenerImpl.tickPlayer:
// absSnapTo(firstGood...)). So a player on a vanilla server is moved twice a tick, by its client's word and by this
// travel; both ways count towards its next step (Entity.moveDist), and either may be the one that takes it. That
// travel is made here too - for what it leaves behind: its velocity, OwnWay, the count and a step. Of nearly everybody,
// nearly always, it is a tick of gravity against the ground, and costs a few comparisons.

// What a vanilla server has of a player by letting it travel, kept from tick to tick - beside its velocity, which is in
// Motion like anybody's: Entity.deltaMovement, what gravity, its jumps, hits, currents and what it climbs have made of
// it on the server, which has no input of it. (One that walks has nothing sideways, however fast it goes.) It moves
// nobody: it is what a client is told to go by when something has hit it, half of it is kept by the next blow, and it
// decides when a step is heard, and how loud a stroke and a splash are.
struct OwnWay {
    bool on_ground = false;  // Entity.onGround(), as its last travel, or its client's word since, left it
    bool stands = false;     // there is a block right under its feet where its client last put it: its travel ends on that
    // Where its last travel ended, before it was put back: there it pushes what it touches (LivingEntity.pushEntities).
    double at[3] = {0, 0, 0};
    // Where it was as it took the step that is Body::heard: in the middle of its packet's move, or at the end of its
    // travel - it is somewhere else by the time that is played.
    double heard_at[3] = {0, 0, 0};
    u8 pushes = 0;  // the jumps that have pushed it on since its last travel (kJumpPushes)
    // (The game's to set.) LivingEntity.isFallFlying, by its client's word.
    bool glides = false;
    bool wings = true;  // (the game's, of who glides) it still wears what it glides with (LivingEntity.canGlideUsing)
    i32 glided = 0;     // (the game's) LivingEntity.fallFlyTicks: for how many ticks it has
    // What its last travel ended at, gliding, hurts by (LivingEntity.handleFallFlyingCollisions: "(float) ((moveHorLength -
    // newMoveHorLength) * 10.0 - 3.0)", where something was in its way): nought or less for nothing. The game's to do.
    float wall = 0.0f;
    bool beside = false;  // Entity.horizontalCollision, of its last travel: something stood in its way (what ends a spin)
};

// #can_glide_through: a vine, which can be climbed and which who glides does not hold on to (LivingEntity.onClimbable).
bool glides_through(world::BlockState state);

// ServerGamePacketListenerImpl.handlePlayerPositionChange, "moved too quickly!": is that further from where the player's tick on
// the server began (`first`: firstGoodX) than its client is believed? Squared, and less what the velocity the server knows of
// takes it in a tick: a hundred - three hundred of who glides - for each of the `packets` since that tick, this one among them.
// Of more than five only one counts.
constexpr bool too_quick(const double first[3], const double to[3], const double vel[3], u32 packets, bool glides) {
    const double x = to[0] - first[0], y = to[1] - first[1], z = to[2] - first[2];
    const double moved = x * x + y * y + z * z;                                          // movedDist
    const double expected = vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2];         // expectedDist
    return moved - expected > (glides ? 300.0 : 100.0) * (packets > 5 ? 1.0 : packets);  // (metersPerTick * deltaPackets)
}

// As fast as a player is ever taken to go along an axis, in blocks a tick: a tick looks at every block on the way. A blast may
// well throw it further than a packet may take it.
inline constexpr double kFastest = 63.0;

// No way is longer than this, squared, that a packet takes a player: no place of a tick is further from where that began than
// the fifth packet of who glides may be, and what its velocity adds (too_quick), and two of them may lie on either side of it.
// But a game rule may say that nobody is asked, and nobody is while the game stands still: a longer way counts towards no step
// then, and is nobody's velocity (a teleport's, that leaves its client's last move: Game::put_down). What a client says is any
// number.
inline constexpr double kFarthestSquared = 4.0 * (5 * 300.0 + 3 * kFastest * kFastest);

// A way of more cells than this is not looked at as one box - of 230 blocks across all three axes that is two million cells -,
// but axis by axis, as it is gone: what stops it there is the same, and the cells are as many as the way is long. (Nor does it go
// up a step then. A client's own steps are in what it says: up first, and then along.) Ten blocks askew, which is as far as a
// client without a velocity is believed, are seven hundred.
inline constexpr double kCellsAtOnce = 1024.0;
// ...and of the way of one that sneaks at an edge (Player.maybeBackOffFromEdge) no more is taken off, squared, than makes it
// "wrongly"
// - more than 0.0625 - whatever follows: five twentieths of a block are at that to the last bit, six are over it.
inline constexpr double kEnoughBeside = 0.07;

// So many jumps of one that sprints push it on in one tick of the server's, by 0.2 each (LivingEntity.jumpFromGround); any more
// lift it, and cost what a jump costs, and push no further. Vanilla has no end to them, and nothing comes off a velocity between
// two packets: a client that jumps forty-five times in every tick would be held at kFastest on both axes, and its travel would
// read the 40,000 blocks of a box that wide each time. By sixteen it goes 36 blocks a tick at the most, all in all, which is a
// sixth of that. An honest client leaves the ground and is back on it every other tick of its own, no sooner - under a low
// ceiling, with a key pressed anew each time -: ten times in a second of its ticks that come at once.
inline constexpr u8 kJumpPushes = 16;

// The legs a body is asked about in one tick: more packets than this in a tick are one leg.
inline constexpr u32 kPlayerLegs = 4;

// ServerGamePacketListenerImpl.handlePlayerPositionChange, what of it is the body's: the player was at
// `from`, and its client says it is at m.pos now, on the ground or not (`yaw`: how it was turned before that
// packet). The jump that is read from it; Entity.move, by what is in its way - which is nothing, of an honest one, whose own
// world stopped it already -: the way that counts and the step it may take (Body::heard),
// the leg (Entity.movementThisTick: `leg`; one of nothing, where it did not get anywhere);
// whether the client is believed (`check`). If it is, setOnGroundWithMovement, and
// updateFallDistanceAndCheckFallDamageForClientControlledEntity - what broke its fall on the way there, how far it fell, a fall
// that ended (Body::landed) - and no fall is left to
// one that went up. If not it is at `from`, still, and a fall is over there if its client says that it stands.
// m.vel: its velocity on the server (OwnWay), before and after; m.pos is not changed.
// True: it was a jump (ServerPlayer.jumpFromGround), which costs something - and gave it a velocity its viewers are to
// hear of (Body::needs_sync), if it is not too weak for one.
//
// What it costs is one look at the blocks its way leads through: where nothing stands anywhere about it, nothing stands where it
// ends, and that is not asked by itself.
bool player_moved(World& w, const Kind& k, Motion& m, Body& b, OwnWay& own, const double from[3], bool on_ground, float yaw,
                  Movement& leg, Checked& check);

// ServerPlayer.doTick -> LivingEntity.tick: Entity.baseTick and LivingEntity's (Body::hurts, burned), and of
// aiStep its own travel - which leaves it where it is, and may take a step (Body::heard) - and applyEffectsFromBlocks
// over the legs its packets made since the last tick (lava_hurts, hurts). `known`: ServerPlayer.getKnownMovement,
// the last of them - what a berry bush asks. `yaw`, `pitch`: where one that glides, or swims, is headed. m.vel is its
// velocity on the server, by which it travels, before and after; m.pos is where its client has it, and stays that.
void player_tick(World& w, const Kind& k, Motion& m, Body& b, OwnWay& own, const Movement* legs, u32 count, const double known[3],
                 float yaw, float pitch);
// The two halves of it, of a player that is using something: what comes of that (LivingEntity.updatingUsingItem) - a draught
// of harming throws who drinks it, a fruit takes its eater elsewhere - comes behind the base tick and before aiStep. The second
// is handed a World of its own, and what the player is by then.
void player_base_tick(World& w, const Kind& k, Motion& m, Body& b);
void player_travel(World& w, const Kind& k, Motion& m, Body& b, OwnWay& own, const Movement* legs, u32 count,
                   const double known[3], float yaw, float pitch);

// ItemEntity.tick: gravity - or the way up, in a fluid - the way out of a block it is stuck in,
// the move, friction. Not the stack's business (merging, age, pickup, what lava does to it). `tick_count`: Entity.tickCount, 1 in
// its first tick; `id`: Entity.getId() - an item at rest only moves every fourth tick, and which is its id's.
// `random_float(rng)`: RandomSource.nextFloat(), drawn only for an item stuck in a block.
Fate item_tick(World& w, Motion& m, Body& b, u32 tick_count, i32 id, float (*random_float)(void*), void* rng);
// PrimedTnt.tick: gravity, the move, drag, the hop off the ground, the fluids around it. Not the fuse.
void tnt_tick(World& w, Motion& m, Body& b);
// What a tick that is put together outside physics.cpp (a boat's, a cart's) asks of this file.
// World::near, open and wet for its length: what the sections hold where the entity is and where its velocity can take it - and
// `beyond` blocks further every way, where its tick may give it another one, or put it elsewhere.
void look_about(World& w, const Kind& k, const Motion& m, double beyond);
// Entity.updateFluidInteraction, true: some fluid was there. Entity.isInLava, and lavaIgnite.
bool touch_fluids(World& w, const Kind& k, Motion& m, Body& b);
bool is_in_lava(const Body& b);
void lava_ignite(const Kind& k, Body& b);
// FallingBlockEntity.tick, the part before it looks where it is: gravity, the move, and what the
// blocks it passed do to it. What follows - landing, or the drag of the air - is the caller's
// (server/blocks/falling.cpp): it depends on the block the entity is.
void falling_move(World& w, Motion& m, Body& b);
// ExperienceOrb.tick, the part that decides where it is: under water it rises, in the open it falls,
// lava throws it up; it is drawn to whom it follows - `toward`: that player's place, half its eye
// height up ("getY() + getEyeHeight() / 2.0"), or null for nobody - and one that is in a block with
// nobody to follow is shot out of it; the move, the blocks' effects, friction, and a bounce off the
// ground. Not its value's business: merging, age, who picks it up, what lava does to it.
// `random_float(rng)`: RandomSource.nextFloat(), drawn for one stuck in a block. `together`: Entity.setSynchronizedRandomSeed's
// ("getUUID().getLeastSignificantBits() ^ level().getGameTime()") - lava throws it by that, for its clients to do the same.
Fate orb_tick(World& w, Motion& m, Body& b, const double* toward, i64 together, float (*random_float)(void*), void* rng);
// LivingEntity.tick for a living entity nobody steers: aiStep with no input - the velocity cut
// off below 0.003, travelInAir (move, then gravity and friction) or travelInFluid - and the
// blocks' effects. Not pushEntities: that takes the others (push_impulse below).
Fate living_tick(World& w, const Kind& k, Motion& m, Body& b);

// ---- what is steered (a Mob with a mind)
//
// A mob's tick is cut around its mind, as a projectile's is around who is in its way: living_begin
// is the tick down to where LivingEntity.aiStep asks the mob what it wants (Mob.serverAiStep: src/ai
// and the game, which write a Steer and turn the mob), living_move is the rest of it - the jump,
// travel with that input, the blocks' effects. living_tick is the two with nothing wanted.

// What a mind hands its body: LivingEntity's xxa, yya and zza (the input: sideways, up, ahead),
// `speed` (what setSpeed wrote: the blocks a tick it walks at with an input of one), whether it
// jumps, and the ticks until it may jump again.
struct Steer {
    float xxa = 0, yya = 0, zza = 0;
    float speed = 0;
    bool jumping = false;
    bool floats = false;  // Mob.jumpInLiquid: "getNavigation().canFloat()" - else a jump in a fluid is 0.3 up, not 0.04
    // Sniffer.jumpFromGround: one that walks somewhere (its MoveControl's speedModifier is over nought) and hardly moves
    // is pushed a tenth of a block ahead by its jump.
    bool pushes_off = false;
    u8 no_jump_delay = 0;
    // Rabbit.getJumpPower: how fast this jump goes up, in tenths of a block a tick, where any other's is its JUMP_STRENGTH, 0.42
    // ("super.getJumpPower(baseJumpPower / 0.42f)") - 0: as any other's. And what of its push is up, in halves
    // (Rabbit.jumpFromGround: "new Vec3(0.0, isBaby() ? 0.5 : 1.5, 1.0)").
    u8 jump_tenths = 0;
    u8 pushes_up = 0;
    // getInputVector: an input this short moves nothing ("lengthSqr() < 1.0E-7").
    bool moves() const {
        const double x = static_cast<double>(xxa), y = static_cast<double>(yya), z = static_cast<double>(zza);
        return x * x + y * y + z * z >= 1.0e-7;
    }
};
// LivingEntity.tick down to aiStep's "ai": Entity.baseTick and LivingEntity's (Body::hurts), and
// the velocity cut off below 0.003. kGone: it fell out of the world.
Fate living_begin(World& w, const Kind& k, Motion& m, Body& b);
// ...which is two: the base tick, and aiStep's first look at the velocity. What a lead does to who is on it stands between them
// (Leashable.tickLeash, the end of Entity.baseTick: Game::tick_leash).
Fate living_base(World& w, const Kind& k, Motion& m, Body& b);
void living_settle(World& w, const Kind& k, Motion& m, const Body& b);
// What of the turning of one on a lead is left a tick later (Leashable.angularFriction): by what lies half a block under it, or
// what it is in.
float angular_friction(const World& w, const Motion& m, const Body& b);
// ...and from aiStep's "jump" on: the jump (jumpFromGround, jumpInLiquid: Body::needs_sync),
// travel(xxa, yya, zza) turned by `yaw` (Entity.yRot, degrees), applyEffectsFromBlocks.
void living_move(World& w, const Kind& k, Motion& m, Body& b, Steer& s, float yaw);
// A goal that moves its mob itself, in the middle of the thought (BreathAirGoal.tick): "mob.moveRelative(speed, new Vec3(mob.xxa,
// mob.yya, mob.zza)); mob.move(MoverType.SELF, mob.getDeltaMovement())". The tick's own move goes on from where this ends, and
// the blocks are asked about both ways.
void stroke(World& w, const Kind& k, Motion& m, Body& b, const Steer& s, float speed, float yaw);
// Ghast.GhastMoveControl.canReach: may one of this size go straight from where it is to `travel` from there? Every block on that
// way but those its box is in by now has to let it by: none of its collision shape is met. One that is `careful` keeps out of
// `avoided` (block ids) besides, goes through a fluid only where it is in one like it already, and wants a block's room about
// it where it comes to, with nothing there that has a shape, a fluid or is avoided. (Each block of the way is read once; how long
// that is, is who asks' to bound.)
struct StraightWay {
    bool careful = false;
    bool in_water = false, in_lava = false;  // Entity.isInWater(), isInLava()
    proto::gen::tag::Block avoided{};        // (asked of one that is careful alone)
};
bool way_is_free(const World& w, const Kind& k, const double from[3], const double travel[3], const StraightWay& how);
// Entity.isUnderWater(): "fluidInteraction.isEyeInFluid(FluidIds.WATER)".
constexpr bool under_water(const Body& b) { return b.eyes_in_water; }
// EntityFluidInteraction.getFluidHeight(tag), isEyeInFluid(tag): of the fluids it is in, those of a tag - `tag`: its bit in
// fluid::kFlags (kInWater, kInLava, kFloatable, kSwimmable), which a pack may set otherwise.
ALWAYS_INLINE bool fluid_has(u32 family, u8 tag) { return (world::fluid::kFlags[world::fluid::kSourceOf[family]] & tag) != 0; }
ALWAYS_INLINE double fluid_height_of(const Body& b, u8 tag) {
    double height = 0.0;
    if (UNLIKELY(b.water_height > 0) && fluid_has(world::fluid::kWaterFamily, tag)) height = b.water_height;
    if (UNLIKELY(b.lava_height > height) && fluid_has(world::fluid::kLavaFamily, tag)) height = b.lava_height;
    return height;
}
ALWAYS_INLINE bool eyes_in_fluid(const Body& b, u8 tag) {
    return (UNLIKELY(b.eyes_in_water) && fluid_has(world::fluid::kWaterFamily, tag)) ||
           (UNLIKELY(b.eyes_in_lava) && fluid_has(world::fluid::kLavaFamily, tag));
}
// ...of a Mob whose tag says NoAI: aiStep without travel (LivingEntity.isEffectiveAi answers no) - it is not
// moved, and the blocks it is in still do to it what they do. (And of one that a player steers, whose client says how far it
// fell: `falls` false, "isLocalInstanceAuthoritative()".)
void living_stay(World& w, const Kind& k, Motion& m, Body& b, bool falls = true);
// ...of who has no mind: what living_tick does behind living_begin.
void living_drift(World& w, const Kind& k, Motion& m, Body& b);

// ---- what flies (Projectile)
//
// A projectile does not move as other entities do (Entity.move): it looks along the way its velocity would
// take it in this tick, and is put where that way ends - at a block, at an entity, or at its end. So nothing
// stops it but what it hits, and what it hits is told (the game: Projectile.onHit).
//
// Who is in the way is not physics' to say - the entities are the game's - so a tick comes in parts, and the
// game asks between them: *_begin looks along the way as far as the blocks let it (Flight), the game cuts that
// short at an entity, *_move puts it there. A tick of one with nobody about is throwable_tick / arrow_tick below:
// what the recordings of a vanilla server are replayed by.
//
// `rot`: Entity.yRot and xRot, in that order - a projectile is turned the way it flies.

// Projectile.lerpRotation: a fifth of the way from `old` to `now`, the short way round.
float lerp_rotation(float old, float now);
// Entity.setXRot: "Math.clamp(xRot % 360.0f, -90.0f, 90.0f)".
float clamp_pitch(float pitch);
// LivingEntity.computeModifiedFriction: "Math.clamp(1 - ((1 - friction) * modifier), 0, 1)", in floats -
// with a modifier of one, the friction it was given.
ALWAYS_INLINE float modified_friction(float friction, float modifier) {
    const float f = 1.0f - (1.0f - friction) * modifier;
    if (f < 0.0f) return 0.0f;
    return f <= 1.0f || f != f ? f : 1.0f;  // Math.min(f, 1): what is no number stays none
}
// Projectile.getMovementToShoot + shoot: thrown along (x, y, z) at `power` blocks a tick, off by what is
// drawn - `drawn`: six of RandomSource.nextDouble(), in order (triangle(0, 0.0172275 * uncertainty) of each
// axis: the first less the second) - and turned that way.
void shoot(Motion& m, float rot[2], double x, double y, double z, float power, float uncertainty, const double drawn[6]);
// Projectile.shootFromRotation(source, xRot, yRot, yOffset, power, uncertainty): the way `source` looks, and
// with what it moves by itself added (`known`: Entity.getKnownMovement; its fall or rise only where it does
// not stand).
void shoot_from_rotation(Motion& m, float rot[2], float x_rot, float y_rot, float y_offset, float power, float uncertainty,
                         const double drawn[6], const double known[3], bool source_on_ground);
// TridentItem.releaseUsing, of riptide: what it throws whoever holds it by - the way that one looks (`x_rot`, `y_rot`), as hard
// as `strength` says -, in float as it is there.
void riptide(float x_rot, float y_rot, float strength, double push[3]);
// The way a crossbow shoots (CrossbowItem.shootProjectile), for `shoot`: the way who holds it looks (`x_rot`, `y_rot`: its
// getViewVector, which of what lives goes by its head), turned by `angle` degrees about what is up to it - in float, as JOML
// has it.
void crossbow_way(float x_rot, float y_rot, float angle, float way[3]);
// ...of one that shoots at somebody, a mob (getProjectileShotVector): the way `to`, turned about what is up to that way - and,
// where that is straight up or down, to who shoots.
void crossbow_way_to(const double to[3], float x_rot, float y_rot, float angle, float way[3]);
// ProjectileDeflection.REVERSE: back the way it came at half of `power` its speed, turned about by 170 to 190
// degrees. `drawn`: RandomSource.nextFloat().
float deflect_reverse(Motion& m, float rot[2], double power, float drawn);  // the turn: 170 degrees, and up to 20 more
// ...with a power of its own along each axis (a trident's: it drops where it hit).
float deflect_reverse(Motion& m, float rot[2], const double power[3], float drawn);

// The way a projectile is about to go: from where it is to where its velocity takes it, or to where a block
// stops it (BlockGetter.clip: ClipContext.Block.COLLIDER, Fluid.NONE).
struct Flight {
    double from[3], to[3];
    world::ClipHit block;  // .hit: `to` is on that block
};
// ThrowableProjectile.tick, of a snowball, an egg, a pearl:
//   throwable_begin   handleFirstTickBubbleColumn, applyGravity, applyInertia (0.99, in water 0.8) - before it
//                     moves - and the look along its way
//   throwable_move    setPos(`at`: the end of that way, or where an entity is in it), updateRotation,
//                     applyEffectsFromBlocks
//   shot_base_tick    Projectile.tick -> Entity.baseTick (kGone: it fell out of the world)
// Between the last two, Projectile.checkLeftOwner - the game's; after them, what it hit is told, if it is still there.
void throwable_begin(World& w, const Kind& k, Motion& m, Body& b, Flight& f);
void throwable_move(World& w, const Kind& k, Motion& m, Body& b, const double from[3], const double at[3], float rot[2]);
Fate shot_base_tick(World& w, const Kind& k, Motion& m, Body& b);
// Entity.baseTick of what does nothing else that is physics' (kCloud, an eye of ender): the fluids it is in, its fire, and
// whether it is under the world.
Fate still_tick(World& w, const Kind& k, Motion& m, Body& b);
// ...of one with nobody about: where a block is in the way, it ends there (Flight::block, for whoever asks).
Fate throwable_tick(World& w, const Kind& k, Motion& m, Body& b, float rot[2], Flight& f);
// AbstractHurtingProjectile.tick, of a small fireball, the dragon's, a wind charge:
//   hurting_begin     applyInertia - "movement.add(movement.normalize().scale(accelerationPower)).scale(inertia)",
//                     0.95, in water 0.8, a wind charge's 1 (Kind::inertia, liquid_inertia) - and the look along its way
//   hurting_move      ProjectileUtil.rotateTowardsMovement(0.2f), setPos(`at`), applyEffectsFromBlocks
//   shot_base_tick    Projectile.tick -> Entity.baseTick
// Between begin and move the game asks whether it is gone (no chunk where it is) and who is in its way; between
// move and the base tick Projectile.checkLeftOwner is the game's, and after them igniteForSeconds(1) and the hit.
void hurting_begin(World& w, const Kind& k, Motion& m, Body& b, double power, Flight& f);
void hurting_move(World& w, const Kind& k, Motion& m, Body& b, const double from[3], const double at[3], float rot[2]);
// FireworkRocketEntity.tick, in the parts the game puts its own between (Game::tick_rocket). Its base tick comes first
// (shot_base_tick). Then, of one that nobody carries, how fast it is: one that was not shot `straight` goes faster - sideways
// by three twentieths of what it does, where nothing stopped it, and up by 0.04 -, and the look along its way (`f`).
void rocket_begin(World& w, Motion& m, Body& b, bool straight, Flight& f);
// ...the look alone, of one that is carried, from where that has it.
void rocket_look(World& w, const Motion& m, const Body& b, Flight& f);
// ...then the move, as anything moves, and the blocks it goes through; as fast as before, whatever stopped it. `old_pos`: where
// it was as the tick began.
void rocket_move(World& w, Motion& m, Body& b, const double old_pos[3]);
// Projectile.updateRotation: turned (yRot, xRot) a fifth of the way to where it goes.
void turn_along(const double vel[3], float rot[2]);
// ...and all of it, of a rocket with nobody about: what it hits is in `f`.
Fate rocket_tick(World& w, Motion& m, Body& b, bool straight, float rot[2], Flight& f);
// FishingHook, in the parts the game puts its own between (Game::tick_fishing_hook):
//   hook_cast         its constructor: from where who casts it stands (`from`: that place, at the height of its eyes) and the way
//                     that one looks, off by what is drawn (`drawn`: six of RandomSource.nextDouble(), a triangle an axis)
//   hook_look         one that flies looks along its way (checkCollision: getHitResultOnMoveVector)
//   hook_stops_short  onHitBlock: it goes as far as the block that stops it at `at` is away - by the square of that, which is
//                     what HitResult.distanceTo gives
//   hook_bobs         one that floats: `over` is how far above the water it would come, `drawn` a RandomSource.nextFloat()
//   hook_move         the rest of its tick: pulled down (`falls`: out of water, in nobody), the move, the blocks it goes
//                     through, its turn; one that `flies` lies still where it came down or against a wall; 0.92 of its speed.
//                     `old_pos`: where it was as the tick began
// shot_base_tick comes before all of them.
void hook_cast(Motion& m, float rot[2], const double from[3], float x_rot, float y_rot, const double drawn[6]);
void hook_look(World& w, const Motion& m, const Body& b, Flight& f);
void hook_stops_short(Motion& m, const double at[3]);
void hook_bobs(Motion& m, double over, float drawn);
void hook_move(World& w, Motion& m, Body& b, bool falls, bool flies, const double old_pos[3], float rot[2]);

// What AbstractArrow keeps that its tick reads and writes.
struct Arrow {
    bool in_ground = false;          // IN_GROUND
    bool has_last_state = false;     // lastState != null
    world::BlockState last_state{};  // lastState: the block it hit (onHitBlock)
    u8 shake = 0;                    // shakeTime: seven ticks after it hit, in which nobody picks it up
    i32 life = 0;                    // ticks in the ground: at 1200 it is gone (tickDespawn; World::arrow_life)
    i32 in_ground_time = 0;          // inGroundTime
    // What a trident has of its own (ThrownTrident):
    float water_inertia = 0.6f;  // getWaterInertia: 0.99, of one
    bool stays = false;          // tickDespawn: one that comes back, to somebody who may have it, lies there for good
};
enum class ArrowTick : u8 { kFlies, kInGround, kGone };
// AbstractArrow.tick, of an arrow:
//   arrow_begin   one that is inside a block's collision shape is in the ground. In the ground: it falls out
//                 if the block is gone (shouldFall, startFalling - `random_float`: three draws), else a tick
//                 of its 1200 passes (kGone at the last), and applyEffectsFromBlocks - kInGround: that was
//                 the tick. Else, kFlies: in water its velocity is cut to 0.6 - for the ticks that follow:
//                 this one goes the way it had - it is turned, and looks along its way
//   arrow_move    stepMoveAndHit: setPos(`at`), applyEffectsFromBlocks(from, at)
//   arrow_stick   onHitBlock, what of it is the arrow's own: a twentieth of a block back out of what it
//                 hit, still, in the ground, shaking
//   arrow_end     0.99 of its velocity out of water, gravity unless it is in the ground now, and
//                 Projectile.tick -> Entity.baseTick
// Between begin and move, Projectile.checkLeftOwner and who is in the way - the game's; between move and
// end, what it hit is told: a block (arrow_stick), an entity.
// One without physics (Body::no_physics: a trident on its way back) goes through all that: no block holds it, though it was
// in the ground a moment ago - and goes on saying so (IN_GROUND) -, nothing is in its way (Flight::block: none), no block does
// anything to it, nothing pulls it down; and it is turned the way it came from.
ArrowTick arrow_begin(World& w, Motion& m, Body& b, Arrow& a, float rot[2], Flight& f, float (*random_float)(void*), void* rng);
void arrow_move(World& w, Motion& m, Body& b, const double from[3], const double at[3]);
// AbstractArrow.move, behind Entity's, of one that something else moves (a piston, a lid: "moverType != MoverType.SELF"): does it
// come loose - "if (shouldFall()) startFalling()"?
bool arrow_pushed(World& w, Motion& m, Arrow& a, float (*random_float)(void*), void* rng);
void arrow_stick(Motion& m, Arrow& a, world::BlockState hit);
Fate arrow_end(World& w, Motion& m, Body& b, const Arrow& a);
// ...of one with nobody about, whatever it hits (Projectile.hitTargetOrDeflectSelf: a block that is air by
// now is no hit).
Fate arrow_tick(World& w, Motion& m, Body& b, Arrow& a, float rot[2], float (*random_float)(void*), void* rng);
// ThrownTrident.tick, of one that is drawn back to its owner, whose eyes are at `eye`: raised towards them at once
// (setPosRaw: a sixty-seventh of the way for each of `loyalty`), and a twentieth of a block a tick faster that way for each -
// before the tick that takes it along (arrow_begin).
void trident_drawn(Motion& m, const double eye[3], i32 loyalty);

// ---- at rest
//
// Most of what a world holds lies still, and what lies still does the same thing tick after
// tick for as long as no block near it changes and nothing pushes it: a living entity nothing
// at all (a tick leaves every bit of it as it was), an item a round of four ticks - gravity
// adds to its fall three times, the fourth it tries the ground, is stopped, and what is left of
// its sideways velocity (under 1e-7: not enough to move it) shrinks by the ground's friction.
// Knowing that, a tick of either costs next to nothing; see server/entities/physics.cpp for who wakes
// them. What is at rest is decided by running the real ticks, never by reasoning about blocks.

// What the tick in which an item at rest tries the ground does to its sideways velocity:
// v = ((v + 0) * factor) * friction - the speed factor and the friction of what it lies on.
struct ItemRest {
    double factor = 1.0, friction = 1.0;
};
// Is this item at rest? `tick_count`: of the tick it had last. Takes its next four ticks on a
// copy and compares each with item_rest_tick(): true if they are the same to the bit and leave
// position and Body as they are - then so are all ticks after them. (Not of one that a wall that lives has to do with:
// World::walled.)
bool item_rests(World& w, const Motion& m, const Body& b, u32 tick_count, i32 id, ItemRest& rest);
// item_tick() for an item at rest, on its velocity alone (nothing else of it changes, and no
// block is read). `phase`: (tickCount + id) & 3 of this tick. True: Entity.needsSync.
ALWAYS_INLINE bool item_rest_tick(double& vx, double& vy, double& vz, u32 phase, const ItemRest& rest) {
    if (phase == 0) {  // the move: stopped by the ground
        vx = (vx + 0.0) * rest.factor * rest.friction;
        vy = 0.0;
        vz = (vz + 0.0) * rest.factor * rest.friction;
        return true;  // its fall of 0.12 a tick is gone: more than a tenth, so viewers hear of it
    }
    if (phase == 1) vx = vx + 0.0, vz = vz + 0.0;  // a velocity that has just run out is -0 for one tick
    vy = vy + -kItem.gravity;
    return false;
}
// Two states that are the same to the bit (but for the sign of a zero in a velocity).
bool same_state(const Motion& a, const Body& x, const Motion& b, const Body& y);
// May setting the block at (x, y, z) matter to an entity of this size that is at rest here?
// Never false when it does: every block a tick at rest reads is within this reach, and so are
// the neighbours of those, whose shapes may change with a block set beside them.
bool block_in_reach(const Motion& m, float width, float height, i32 x, i32 y, i32 z);

// The block at Entity.getBlockPosBelowThatAffectsMyMovement ("getOnPos(0.500001f)"), of what lives.
world::BlockState block_that_affects(const World& w, const Motion& m, const Body& b);

// Entity.setOnGround(onGround): the flag, and the block it then stands on (a teleport does this).
void set_on_ground(World& w, float width, float height, const Motion& m, Body& b, bool on_ground);

// Entity.push(Entity), the arithmetic: called as a.push(b), a gets (-xa, -za) and b gets
// (xa, za) added to its velocity - if each is pushable. False when the two stand within
// a hundredth of a block of each other: then nothing is pushed.
bool push_impulse(const double a_pos[3], const double b_pos[3], double& xa, double& za);

}  // namespace phys
