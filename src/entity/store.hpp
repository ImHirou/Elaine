// SPDX-License-Identifier: GPL-3.0-or-later
// Store: every entity of a dimension - players, mobs, items, whatever comes - in ONE table of
// parallel arrays (SoA) indexed by a dense entity index.
//
// Why one table and not "players here, mobs there": the passes that dominate the tick treat an
// entity as a point that moves and has to be shown to whoever is near - they do not care what it
// is. One table means one tracker pass, one id space, one handle type and one set of columns for
// plugins. What differs between kinds lives beside the table, keyed by the same index:
//
//   * players are the rows [0, players()): the PLAYER PREFIX. A player's entity index is its
//     player index, so the game's per-player columns (connection, view, inventory) line up with
//     these without a lookup, and "all viewers" is a contiguous range for the visibility scan;
//   * what only some kinds have (AI state, an inventory) belongs in side tables keyed by slot,
//     iterated on their own - not in columns every row pays for. (`item` is a column all the
//     same: an item entity, a thrown potion, an item frame, a display each show one stack, and
//     the tracker reads it as it reads the other synchronized values.)
//
// Rows move: removal fills the hole with the last row (twice for a player, to keep the prefix
// dense), so a dense index is valid only until the next create/destroy. Everything that outlives
// that - packets on the wire, plugins, references between entities - uses the SLOT: a stable
// index that is reused only after its entity is gone, paired with a generation in a Handle.
// The network entity id is slot + 1: ids stay small (one or two VarInt bytes in every movement
// packet, for the whole uptime) and "which entity is id N" is an array lookup.
//
// A client names what it sees by that id alone, and it goes on seeing - and hitting - what is gone
// for as long as its line takes to say so. Vanilla never gives an id twice
// (ServerLevel.getNextEntityId: one counter, which only grows). Here a freed slot RESTS before it is
// another entity's (kRestMs), the one freed first is the first to be given again, and the table
// grows meanwhile: ten thousand entities made and gone in a minute are five thousand slots that rest.
//
// The slots [0, seats()) are players' SEATS (docs/conventions/dimensions.md, "Ids and handles"):
// a player is created in the seat it was given (entity::Seats), which is its own while it is
// online, so its id is the same in every dimension's store and no other entity a client is shown
// has it. (A seat does not rest: whoever is given it has to log in and load the world first.)
// Everything else takes a slot from seats() up. The cost: the 127 one-byte ids are
// players' alone, so with more than 127 seats (max-players is 500 by default) no other entity has one.
//
// An ender dragon takes NINE slots in a row: a client numbers its eight parts itself, the dragon's id and one to eight
// (EnderDragon.recreateFromPacket), and names them when it hits one. The eight have no row - by_net_id finds nothing there,
// dragon_of_part whose they are - and are nobody else's, while the dragon is there or ever after: the nine rest together, and
// are the next dragon's.
//
// Tick thread only.
#pragma once

#include <bit>
#include <cstdint>
#include <string>
#include <vector>

#include "base/types.hpp"
#include "entity/attributes.hpp"
#include "entity/by_slot.hpp"
#include "entity/effects.hpp"
#include "entity/identity.hpp"
#include "entity/leads.hpp"
#include "entity/riding.hpp"
#include "entity/teams.hpp"
#include "entity/waypoint_icon.hpp"
#include "item/stack.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ENTITIES_HPP

namespace entity {

inline constexpr u32 kNone = ~0u;

// (dimension, generation, slot) in one integer, which a plugin will hold as it is (docs/plugins.md): the slot in the low 24 bits,
// the generation in the 32 above, the index of the store's dimension in the top eight. The generation is never 0: a handle of one
// dimension's store resolves to nothing in another's (never to whatever has that slot there), and 0 is never a live handle,
// whatever the dimension.
using Handle = u64;
inline constexpr u32 kSlotBits = 24, kGenBits = 32, kDimensionBits = 8;
inline constexpr u32 kDimensions = 1u << kDimensionBits;  // what those bits can name (server/dimensions.hpp: how many there are)
inline constexpr u32 kMaxEntities = (1u << kSlotBits) - 1;  // also the mask of a handle's slot
static_assert(kSlotBits + kGenBits + kDimensionBits == 64);
static_assert(UuidIndex::kSlotBits == kSlotBits && UuidIndex::kNoSlot == kNone);

// The slots a dragon takes: its own, and its parts' behind it (EnderDragon.subEntities).
inline constexpr u32 kDragonParts = 8, kDragonSlots = 1 + kDragonParts;

inline constexpr Handle handle_of(u32 dimension, u32 generation, u32 slot) {
    return u64{dimension} << (kSlotBits + kGenBits) | u64{generation} << kSlotBits | slot;
}
// The dimension a handle names (its store's dimension()).
inline constexpr u32 handle_dimension(Handle h) { return static_cast<u32>(h >> (kSlotBits + kGenBits)); }
// What a slot's handle becomes when its entity goes: the next generation, wrapping past 0 to 1, of the same slot and dimension.
inline constexpr Handle next_in_slot(Handle h) {
    const u32 next = static_cast<u32>(h >> kSlotBits) + 1;
    return handle_of(handle_dimension(h), next ? next : 1, static_cast<u32>(h) & kMaxEntities);
}

// Who hands out seats: a player's slot in every Store is its seat, a number below
// Settings::seats() (max-players, and those that ops.json lets in past it),
// that is its own while it is online (see the top). The lowest free one, so that ids stay small -
// the first 127 players have one-byte ids. The hub's (server/hub.hpp): one for the whole server,
// whichever dimension the player is in. A join and a leave: a cold path.
class Seats {
  public:
    explicit Seats(u32 count);
    u32 count() const { return count_; }
    u32 take();           // the lowest free seat, kNone if every one is taken
    void give(u32 seat);  // a seat that was taken is free again

  private:
    std::vector<u64> free_;  // bit set: the seat is free
    u32 count_;
};

namespace flag {                                     // Store::flags
inline constexpr u16 kOnGround = 1 << 0;             // Entity.onGround
inline constexpr u16 kNeedsSync = 1 << 1;            // Entity.needsSync: got an impulse, viewers hear its velocity at once
inline constexpr u16 kSyncVelocity = 1 << 2;         // Entity.syncVelocity: the same, and its own client hears it too
inline constexpr u16 kMoved = 1 << 3;                // who-sees-whom must be re-evaluated for it (set on creation and on
                                                     // every movement packet of a player; cleared by the tracker)
inline constexpr u16 kLiving = 1 << 4;               // LivingEntity: movement is sent as stepped paths
inline constexpr u16 kTrackDeltas = 1 << 5;          // EntityType.trackDeltas: velocity is sent with movement
inline constexpr u16 kNoGravity = 1 << 6;            // Entity.DATA_NO_GRAVITY, synchronized: write it with set_no_gravity()
inline constexpr u16 kPrecise = 1 << 7;              // Entity.requiresPrecisePosition: every update is an absolute position
                                                     // (a primed TNT that touches a block)
inline constexpr u16 kHorizontalCollision = 1 << 8;  // Entity.horizontalCollision, verticalCollision: what its last move ran
inline constexpr u16 kVerticalCollision = 1 << 9;    // into (an item against a block is not shown rounded into it)
inline constexpr u16 kSyncPosition = 1 << 10;        // Entity.syncPosition: it bounced - its viewers hear where it is at once
inline constexpr u16 kSpectator = 1 << 11;           // ServerPlayer.isSpectator: shown to no player who is none itself
inline constexpr u16 kCameraAway = 1 << 12;          // a player whose camera is another entity: shown to no spectator
                                                     // (both count when a pair is next looked at: kMoved)
inline constexpr u16 kAttrSync = 1 << 13;            // AttributeMap.attributesToSync is not empty: with its next update
                                                     // those who are to know are told (Attributes::to_sync)
inline constexpr u16 kGone = 1 << 14;                // a player that died, when its death is over (Entity.remove(KILLED)):
                                                     // out of the level until it comes back - shown to nobody, shown nothing
inline constexpr u16 kMounted = 1 << 15;             // it sits on something, or something sits on it: Store::riding says who
static_assert((kOnGround | kNeedsSync | kSyncVelocity | kMoved | kLiving | kTrackDeltas | kNoGravity | kPrecise |
               kHorizontalCollision | kVerticalCollision | kSyncPosition | kSpectator | kCameraAway | kAttrSync | kGone |
               kMounted) == kOnGround + kNeedsSync + kSyncVelocity + kMoved + kLiving + kTrackDeltas + kNoGravity + kPrecise +
                                kHorizontalCollision + kVerticalCollision + kSyncPosition + kSpectator + kCameraAway + kAttrSync +
                                kGone + kMounted);
}  // namespace flag

// Store::dirty, beside the synchronized values: the list of who sits on it is another (ServerEntity.sendChanges looks at that
// before anything else). No value has an id so high.
inline constexpr u32 kPassengersDirty = 1u << 31;

// Entity.DATA_SHARED_FLAGS_ID bits (Entity.FLAG_*).
namespace shared_flag {
inline constexpr u32 kOnFire = 0, kShiftKeyDown = 1, kSprinting = 3, kSwimming = 4, kInvisible = 5, kGlowing = 6, kFallFlying = 7;
}  // namespace shared_flag

// Store::living_flags: LivingEntity.DATA_LIVING_ENTITY_FLAGS (LIVING_ENTITY_FLAG_IS_USING, _OFF_HAND, _SPIN_ATTACK).
namespace living_flag {
inline constexpr u8 kUsingItem = 1, kOffHand = 2, kSpinAttack = 4;
}  // namespace living_flag

inline constexpr u8 kMainHandLeft = 0, kMainHandRight = 1;  // HumanoidArm ids; right is Avatar.DEFAULT_MAIN_HAND

// Store::shot_flags, of an arrow: AbstractArrow.FLAG_CRIT and FLAG_NOPHYSICS as ID_FLAGS has them, and IN_GROUND; of a
// small fireball, whether its item was set; of a firework rocket, whether it was shot at an angle.
namespace shot {
inline constexpr u8 kCritical = 1, kNoPhysics = 2, kInGround = 4;
// A small fireball's Fireball.DATA_ITEM_STACK was set (setItem: by a tag it was read from) - and is no longer the
// default its viewers know; one a blaze shot never was.
inline constexpr u8 kItemSet = 8;
// A cloud: AreaEffectCloud.DATA_WAITING.
inline constexpr u8 kWaiting = 16;
// A firework rocket: FireworkRocketEntity.DATA_SHOT_AT_ANGLE.
inline constexpr u8 kAtAngle = 32;
// A fishing hook: FishingHook.DATA_BITING.
inline constexpr u8 kBiting = 64;
// A wither's skull: WitherSkull.DATA_DANGEROUS, a blue one.
inline constexpr u8 kDangerous = 128;
static_assert((kCritical | kNoPhysics | kInGround | kItemSet | kWaiting | kAtAngle | kBiting | kDangerous) ==
              kCritical + kNoPhysics + kInGround + kItemSet + kWaiting + kAtAngle + kBiting + kDangerous);
inline constexpr i32 kNoColor = -1;  // Arrow.NO_EFFECT_COLOR: ID_EFFECT_COLOR of an arrow that carries no potion
}  // namespace shot

// Store::shot_flags, of an end crystal: EndCrystal.DATA_BEAM_TARGET is present (where it goes is in start_pos), and
// DATA_SHOW_BOTTOM is false.
namespace crystal {
inline constexpr u8 kBeam = 1, kNoBottom = 2;
}  // namespace crystal

// The columns as plain C data: what the plugin API will copy out of for a module (docs/plugins.md), many rows in one
// call and not a call per entity. Valid until the next create/destroy.
struct Columns {
    u32 count;    // rows in use
    u32 players;  // rows [0, players) are players
    const double *x, *y, *z;
    const double *vx, *vy, *vz;
    const float *yaw, *pitch, *head_yaw;
    const u16* flags;
    const u16* type;
    const u32* slot;  // a player's is its seat
};

// "extends ItemFrame"; "extends HangingEntity", which hangs on a wall and faces away from it (Store::hung_dir); "extends
// BlockAttachedEntity", which is put to a block (Store::hung_at) and goes nowhere: server/entities/hanging.cpp. (A lead's
// knot is one too, but is put to no side of a block and has nothing of a Hung's: Game::attached, server/entities/leashes.cpp.)
constexpr bool is_frame(u32 type) {
    return type == proto::gen::entity_type::kItemFrame || type == proto::gen::entity_type::kGlowItemFrame;
}
constexpr bool hangs(u32 type) { return is_frame(type) || type == proto::gen::entity_type::kPainting; }
constexpr bool is_attached(u32 type) { return hangs(type) || type == proto::gen::entity_type::kCushion; }

// What a tag can say of an entity, and few entities are told (Entity.load and the classes below
// it): a name, whether it is heard, an armor stand's pose. `bits` are cold::k*.
namespace cold {
inline constexpr u16 kNameVisible = 1, kSilent = 2, kInvulnerable = 4;                 // Entity
inline constexpr u16 kNoAi = 8, kPersistent = 16, kLeftHanded = 32, kPickUpLoot = 64;  // Mob
inline constexpr u16 kAgeLocked = 128;                                                 // AgeableMob
inline constexpr u16 kShowArms = 256, kNoBasePlate = 512, kMarker = 1024;              // ArmorStand
// What a tag said and an effect may say too: the shared flag is either's (Entity.hasGlowingTag;
// ArmorStand.invisible, which is that entity's whole say in whether it is seen).
inline constexpr u16 kGlowing = 2048, kInvisible = 4096;
inline constexpr u16 kEffectAmbience = 8192;  // LivingEntity.DATA_EFFECT_AMBIENCE_ID, as it was last set
inline constexpr u16 kSleeping = 16384;       // LivingEntity.SLEEPING_POS_ID is present: Cold::sleeping_pos is the bed it lies in
// Cold::monster: what a monster's class shows of it, or a tag says and saves. kAggressive is Mob's (the bit 4 of
// DATA_MOB_FLAGS_ID: its arms are up); a zombie that is a baby (Zombie.DATA_BABY_ID) and one that breaks doors
// (canBreakDoors: Game::set_can_break_doors); a creeper that is charged (DATA_IS_POWERED), lit by a hand
// (DATA_IS_IGNITED) and swelling (DATA_SWELL_DIR is 1, not -1); a spider at a wall (Spider.DATA_FLAGS_ID's bit 1);
// a zombie or a skeleton that is becoming another (ConversionTracker.isConverting: DATA_DROWNED_CONVERSION_ID,
// DATA_STRAY_CONVERSION_ID - a client shakes it), and a zombie that the frost makes another (DATA_FROSTBITE_CONVERSION_ID); a
// bogged that is shorn (Bogged.DATA_SHEARED) and a snow golem whose pumpkin is off (SnowGolem.DATA_PUMPKIN_ID without its bit 16:
// kSheared too, though it is no monster); an enderman that is after somebody (Enderman.DATA_CREEPY: its jaw is open) and one that
// was stared at (DATA_STARED_AT: a client that is told both plays the stare); a blaze that is charged (Blaze.DATA_FLAGS_ID's bit
// 1: its client shows it burning); a polar bear that stands up (PolarBear.DATA_STANDING_ID - an animal's, kept here all the
// same); an iron golem a player built (IronGolem.DATA_FLAGS_ID's bit 1 - no monster's either); a hoglin that does not become a
// zoglin (Hoglin.DATA_IMMUNE_TO_ZOMBIFICATION: an animal's too - the client of one that does shakes it by this and the place).
inline constexpr u16 kAggressive = 1, kBabyZombie = 2, kBreaksDoors = 4, kPowered = 8, kIgnited = 16, kSwelling = 32,
                     kClimbing = 64, kConverting = 128, kSheared = 256, kCreepy = 512, kStaredAt = 1024, kCharged = 2048,
                     kStanding = 4096, kPlayerCreated = 8192, kImmuneToZombification = 16384, kFreezing = 32768;
// (Each a bit of its own, and there is no other in a u16: the next of them wants a field that is wider.)
static_assert(u32{kAggressive} + kBabyZombie + kBreaksDoors + kPowered + kIgnited + kSwelling + kClimbing + kConverting +
                  kSheared + kCreepy + kStaredAt + kCharged + kStanding + kPlayerCreated + kImmuneToZombification + kFreezing ==
              0xFFFF);
}  // namespace cold
// Cold::horse, as AbstractHorse.DATA_ID_FLAGS has it: tamed, bred by a player, grazing, on its hind legs, its mouth open.
namespace horse {
inline constexpr u8 kTame = 2, kBred = 8, kEating = 16, kStanding = 32, kOpenMouth = 64;
}
// Cold::tame, as TamableAnimal.DATA_FLAGS_ID has it: it sits, and it is somebody's.
namespace tame {
inline constexpr u8 kSits = 1, kTame = 4;
}
// "extends TamableAnimal": what Cold::tame and Cold::owner are written for (server/mobs/tame.cpp).
constexpr bool is_tamable(u32 type) {
    namespace types = proto::gen::entity_type;
    return type == types::kWolf || type == types::kCat || type == types::kParrot || type == types::kNautilus ||
           type == types::kZombieNautilus;
}
// Cold::mount.
namespace mount {
inline constexpr u8 kDash = 1, kSuffocating = 2, kChest = 4;
}
// A camel, and a camel husk (CamelHusk extends Camel): the horses that are here - what Cold::horse is written for, and
// Cold::last_pose_tick.
constexpr bool is_camel(u32 type) {
    return type == proto::gen::entity_type::kCamel || type == proto::gen::entity_type::kCamelHusk;
}
// Cold::state of a goat, whose class shows three values of a bit each: DATA_IS_SCREAMING_GOAT, and DATA_HAS_LEFT_HORN
// and DATA_HAS_RIGHT_HORN - of its horns the ones it has lost, for it is made with both.
namespace goat {
inline constexpr u8 kScreaming = 1, kNoLeftHorn = 2, kNoRightHorn = 4;
}  // namespace goat
// ...and of a creaking, whose class shows three values of a bit each - CAN_MOVE (made with it: kFrozen is the want of it),
// IS_ACTIVE, IS_TEARING_DOWN - and where its heart is: HOME_POS, which is Cold::home_pos while kHasHome says there is one.
namespace creaking {
inline constexpr u8 kFrozen = 1, kActive = 2, kTearingDown = 4, kHasHome = 8;
}  // namespace creaking
// VillagerData.DEFAULT_TYPE by its id (gen::villager_type::kPlains: server/save/entity_tags.cpp holds the two together).
inline constexpr u8 kPlainsVillager = 2;
// Cold::air of an entity nothing has taken any breath of: all its kind holds (Entity.getMaxAirSupply). No int: a tag's `Air`
// may be any of those.
inline constexpr i64 kFullAir = INT64_MIN;
inline constexpr u64 kNotGrowing = ~0ull;            // Cold::grows_at of what does not age
inline constexpr float kDefaultDropChance = 0.085f;  // DropChances.DEFAULT_EQUIPMENT_DROP_CHANCE: Cold::drop_chance as it is made
static_assert(item::equip::kCount == 8, "Cold::drop_chance is made with eight");
// Sniffer.State, by its id: what a sniffer does, as it is shown (Cold::state).
namespace sniffer {
inline constexpr u8 kIdling = 0, kFeelingHappy = 1, kScenting = 2, kSniffing = 3, kSearching = 4, kDigging = 5, kRising = 6;
}

struct Cold {
    std::vector<u8> name;           // CustomName: a text component as a tag (type, payload); empty: none
    std::vector<u8> data;           // `data`: a compound of anybody's (CustomData), type and payload; empty: none
    std::vector<std::string> tags;  // Tags (Entity.getTags)
    float health = -1.0f;           // LivingEntity's; below 0: its type's maximum
    float absorption = 0.0f;        // LivingEntity.absorptionAmount (a player's: DATA_PLAYER_ABSORPTION_ID)
    i32 score = 0;                  // Player.DATA_SCORE_ID: the experience points it was ever given (a player's)
    // Player.DATA_SHOULDER_PARROT_LEFT, DATA_SHOULDER_PARROT_RIGHT: the variant of the parrot that sits there and one, which is
    // what the wire has; 0: none (set_shoulder_parrot)
    u8 shoulder_parrot[2] = {0, 0};
    item::ItemStack worn[item::equip::kCount];  // what a mob or an armor stand holds and wears, by EquipmentSlot
    // Mob.dropChances (DropChances): the chance it leaves what it holds or wears in a slot when it dies, by EquipmentSlot -
    // over 1, "preserved": left whoever kills it, and whole (Mob.dropCustomDeathLoot). Of a mob only; nought to
    // Float.MAX_VALUE, as its codec has it (NON_NEGATIVE_FLOAT).
    float drop_chance[item::equip::kCount] = {kDefaultDropChance, kDefaultDropChance, kDefaultDropChance, kDefaultDropChance,
                                              kDefaultDropChance, kDefaultDropChance, kDefaultDropChance, kDefaultDropChance};
    float pose[6][3] = {};  // an armor stand's Rotations: head, body, left arm, right arm, left leg, right leg
    // AgeableMob: its age as a tag said it - of one that is growing up (grows_at is a tick) below nought, and how
    // far below is counted from that tick (Game::age_of).
    i32 age = 0, forced_age = 0;
    // The pass over the entities in which a baby is grown - later by those that went by where its chunk did not tick
    // (Game::passed_by); kNotGrowing: it does not age. `grows_entered`: ...as it was when that was last entered among those
    // who grow (Game::grow_up_due): what else is found of it there is of an age it has no more.
    u64 grows_at = kNotGrowing, grows_entered = kNotGrowing;
    // What a farm animal is one of, as its id and one - 0: what its kind is made as. `variant`: a cow's, a pig's, a
    // chicken's of their registries (DATA_VARIANT_ID), a mooshroom's (MushroomCow.Variant: DATA_TYPE); `sound`: the
    // sound variant of the three (DATA_SOUND_VARIANT_ID). `wool`: Sheep.DATA_WOOL_ID as it is - a DyeColor in the
    // low four bits, 16 for one that is shorn.
    u8 variant = 0, sound = 0, wool = 0;
    u8 arrows = 0;    // LivingEntity.DATA_ARROW_COUNT_ID: the arrows that stick in it (set_arrow_count)
    u8 stingers = 0;  // ...DATA_STINGER_COUNT_ID: the stings that bees left in it (set_stinger_count)
    u16 monster = 0;  // cold::kAggressive ...: what a monster shows (set_monster)
    // Armadillo.ARMADILLO_STATE: an ArmadilloState's id; Shulker.DATA_PEEK_ID: how far it is open, 0..100;
    // Sniffer.DATA_STATE: a Sniffer.State's id, of entity::sniffer (set_state); a goat's: goat::kScreaming ...; a
    // creaking's: creaking::kFrozen ... (set_creaking); EnderDragon.DATA_PHASE: an EnderDragonPhase's id and one (0: it
    // is made as one that hovers).
    u8 state = 0;
    // A shulker's: Shulker.DATA_ATTACH_FACE_ID, a Direction (down, as it is made) - and its colour is `variant`,
    // a DyeColor and one (DATA_COLOR_ID; 0: none, which the wire has as 16).
    u8 attach = 0;
    u8 horse = 0;            // AbstractHorse.DATA_ID_FLAGS: horse::k* (set_horse_flag)
    i32 temper = 0;          // AbstractHorse.temper: kept, and read by nothing of a camel's
    i64 last_pose_tick = 0;  // Camel.LAST_POSE_CHANGE_TICK: when it stood up, or - below nought - lay down (set_last_pose_tick)
    u32 carried = 0;         // Enderman.DATA_CARRY_STATE: the block state it carries; 0 (air): none (set_carried)
    // Frog.DATA_TONGUE_TARGET_ID: the network id of what its tongue is out for; 0: nothing (set_tongue_target)
    i32 tongue_target = 0;
    i32 home_pos[3] = {0, 0, 0};  // Creaking.HOME_POS: the block of the creaking heart that made it (set_creaking_home)
    i64 air = kFullAir;           // Entity.DATA_AIR_SUPPLY_ID, an int
    i32 portal_cooldown = 0, ticks_frozen = 0;
    i32 disabled_slots = 0;  // ArmorStand
    i32 drop_seed_at = 0;    // Sniffer.DATA_DROP_SEED_AT_TICK: the tick of its own its digging gives a seed at (0: as it is made)
    u64 sleeping_pos = 0;    // LivingEntity.SLEEPING_POS_ID as the wire packs a BlockPos, while cold::kSleeping says there is one
    i16 fire = 0;
    u16 bits = 0;
    u8 posed = 0;  // which of the six poses a tag set (bit = index)
    // ItemEntity.target (`Owner`): who alone may pick the item up - and it lies with none that is another's.
    bool has_taker = false;
    Uuid taker{};
    // AbstractHurtingProjectile.accelerationPower, of a fireball that is not as it is made (a tag said so, or it was deflected)
    // and of a wind charge that was thrown (none): what it speeds up by a tick, and what its viewers are told behind its
    // velocity.
    double power = 0.1;
    // Villager.DATA_VILLAGER_DATA and ZombieVillager's (VillagerData): of which kind it is (villager_type), of which trade
    // (villager_profession), and how far in it. Level 0: it is what it was made as - of the plains, with no trade, or a zombie
    // villager with one that was drawn -, on the first level, and nobody is told: a client makes one as that by itself, but for
    // the trade. `villager_settled`: VillagerDataFinalized - its biome makes it another kind no more.
    u8 villager_type = kPlainsVillager, villager_profession = 0;
    bool villager_settled = false;
    i32 villager_level = 0;
    // Entity.invulnerableTime, as the count of its own ticks (Entity.tickCount) it is over at: nothing hurts it before. 0: none.
    i32 safe_until = 0;
    i32 horse_variant = 0;  // Horse.DATA_ID_TYPE_VARIANT: its coat, and its markings << 8; Llama.DATA_VARIANT_ID
    // What is ridden: Pig.DATA_BOOST_TIME and Strider's (for how long it runs: a client counts it down by itself), and of
    // mount::k*: Camel.DASH, Strider.DATA_SUFFOCATING, AbstractChestedHorse.DATA_ID_CHEST. Llama.DATA_STRENGTH_ID.
    i32 boost_time = 0;
    u8 mount = 0;
    i32 llama_strength = 0;
    // What is tame (TamableAnimal, server/mobs/tame.cpp): DATA_FLAGS_ID - tame::k* (set_tame_flag) -, DATA_OWNERUUID_ID
    // (set_owner: whose it is, wherever that one is), and orderedToSit, which nobody is told.
    u8 tame = 0;
    bool told_to_sit = false;
    Ref owner;
    // Of who goes into a bucket (entity/bucketed.hpp): the int its class shows - an axolotl's and a tropical fish's variant, a
    // salmon's size, how far a pufferfish is blown up; of a tadpole its age, which is shown to nobody - less what one is made as
    // (Game::set_figure); and FROM_BUCKET.
    i32 figure = 0;
    bool from_bucket = false;
    // AreaEffectCloud.DATA_PARTICLE as the wire has it - the particle's type, its options (set_cloud_particle); empty: as it is
    // made.
    std::vector<u8> particle;
    // MushroomCow.stewEffects: what the flower a brown one was fed gives its next stew - a value of the component
    // suspicious_stew_effects as a stack keeps it. Empty: null.
    std::vector<u8> stew;
    // What its class does nothing with but keep it - what a zombie villager sold and had heard as a villager
    // (mob_zombie_villager.cpp) -: a compound, type and payload, of those entries of the tag it was made of. Empty: none.
    std::vector<u8> unread;
    // Mob.lootTable and lootTableSeed ("DeathLootTable", "DeathLootTableSeed"): what it leaves when it dies in the place of its
    // type's, by its name in full; empty: its type's.
    std::string death_table;
    i64 death_seed = 0;
    // What its classes show of themselves and none of the fields above is for: the words of gen::shown's values of its type
    // (Store::set_shown). Empty: every one is what it was made as.
    std::vector<i64> shown;

    // setVillagerData, of a villager or a zombie villager (`type`): from now on it is this. (Of a villager that is what a client
    // makes one as nobody is told; of a zombie villager that was given a trade everybody is.)
    void be_villager(u32 type, u8 kind, u8 trade, i32 level) {
        villager_type = kind, villager_profession = trade, villager_level = level > 1 ? level : 1;
        if (type == proto::gen::entity_type::kVillager && kind == kPlainsVillager && trade == 0 && villager_level == 1)
            villager_level = 0;
    }
};

class Store {
  public:
    // Rows that changed their dense index during a create/destroy, for whoever keeps arrays in step.
    struct Moves {
        struct Move {
            u32 from, to;
        } m[2];
        u32 n = 0;
    };

    // `seats`: Settings::seats() - the slots [0, seats) are players' (see the top). `dimension`: the
    // index every handle of this store names, below kDimensions. `most`: how many slots there may be - fewer than a handle can
    // name in a test alone, which would need sixteen million rows to come to the end of them.
    explicit Store(u32 seats = 0, u32 dimension = 0, u32 most = kMaxEntities);
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    u32 size() const { return n_; }
    u32 players() const { return players_; }
    u32 capacity() const { return cap_; }  // a multiple of 64; rows past size() are zeroed
    u32 seats() const { return seats_; }
    u32 dimension() const { return dimension_; }
    // How long a freed slot rests: what a keep-alive may take (Game::keepalives), so longer than the line of any
    // client that is still here. No more than kMostResting rest at a time, for every array that is kept by slot is
    // as long as the highest slot: where a thousand entities a tick are made and gone, one rests for three seconds.
    static constexpr u32 kRestMs = 30'000, kMostResting = 1u << 16;
    // Milliseconds, as the game's loop last read them (Game::run); it goes round after 49 days, which nothing minds.
    // Not ticks: a sprint's take no time, and a client's line is no shorter for it.
    u32 clock_ms = 0;

    // How many more entities that are not players can be made: their slots are those from
    // seats() up to the last (`most`), one each - but for what dragons have, or had. Whatever is not a player asks this before
    // it is made (the game's "create gave none"), not size(), which counts the players - they have their seats.
    u32 room() const {
        const u32 dragons = dragon_runs_ - static_cast<u32>(resting_runs_.size());
        return most_ - seats_ - dragon_runs_ * kDragonSlots - (n_ - players_ - dragons);
    }
    // (Whoever asks may be about to make a dragon: a table that has no nine slots for one is full.)
    bool full() const { return room() == 0 || (resting_runs_.empty() && slot_dense_.size() + kDragonSlots > most_); }

    // Adds a row and returns its index: players() - 1 for a player (the row that was there, if
    // any, moves to the end and is reported), size() - 1 for anything else. A player is given its
    // seat - below seats(), not in use - and is made in that slot; anything else is given none
    // and must have room().
    u32 create(u32 type, bool player, Uuid id, double px, double py, double pz, float yaw_deg, float pitch_deg, Moves& moved,
               u32 seat = kNone);
    void destroy(u32 ei, Moves& moved);

    // ---- identity
    // ---- what few entities have: a name, tags, what a tag said of them (Cold). Kept by slot,
    // away from the columns: nothing walks it, it is read when an entity is shown or saved.
    const Cold* cold(u32 ei) const {
        const u32 s = slot[ei];
        return s < cold_of_slot_.size() && cold_of_slot_[s] ? &cold_[cold_of_slot_[s] - 1] : nullptr;
    }
    Cold& make_cold(u32 ei);
    // ...and what every living entity has, most of them only as their type has it: attributes,
    // by slot too. Read them freely; write them through the game (server/entities/attributes.cpp).
    Attributes attrs{*this};
    // ...and what few of them have at a time: mob effects, by slot. Read them freely; write
    // them through the game (server/entities/effects.cpp).
    Effects effects;
    // ...and who is on a lead, and what a mob may not stray from (entity/leads.hpp), by slot. Read them freely; write them
    // through the game (server/entities/leashes.cpp).
    BySlot<Lead> leads;
    BySlot<Home> homes;
    // ...and what stands for it on a locator bar, of whoever was given something else than all have (entity/waypoint_icon.hpp).
    BySlot<WaypointIcon> icons;
    // ...and which team each is of (entity/teams.hpp), by slot. Ask it through the game (Game::team_of).
    Teams teams;

    // ---- who sits on whom (entity/riding.hpp), by slot. Read it freely; the game alone writes it, by these two - of rows -,
    // which keep flag::kMounted and tell the tracker (kPassengersDirty). (server/riding.cpp: Game::start_riding, stop_riding.)
    Riding riding;
    bool mounted(u32 ei) const { return (flags[ei] & flag::kMounted) != 0; }
    void board(u32 who, u32 vehicle, bool in_front);
    void get_off(u32 who);
    // ...and what boats and carts show of themselves: an entity's, or what one is made as.
    BySlot<Hull> hulls;
    const Hull& hull(u32 ei) const {
        static const Hull kAsMade;
        const Hull* h = hulls.find(slot[ei]);
        return h ? *h : kAsMade;
    }

    Handle handle(u32 ei) const { return handle_of_slot_[slot[ei]]; }
    // The row a handle refers to, kNone if that entity is gone.
    u32 resolve(Handle h) const {
        const u32 s = static_cast<u32>(h) & kMaxEntities;
        return s < slot_dense_.size() && handle_of_slot_[s] == h ? slot_dense_[s] : kNone;
    }
    i32 net_id(u32 ei) const { return static_cast<i32>(slot[ei]) + 1; }
    u32 by_net_id(i32 id) const { return by_slot(static_cast<u32>(id) - 1); }
    // Level.getEntityOrPart, where by_net_id finds nobody: the row of the dragon that `id` is a part of, and which of the
    // eight (EnderDragon.subEntities) - or kNone.
    u32 dragon_of_part(i32 id, u32& part) const {
        const u32 s = static_cast<u32>(id) - 1;
        for (u32 behind = 1; behind < kDragonSlots && behind <= s; ++behind) {
            const u32 row = by_slot(s - behind);
            if (row == kNone) continue;
            if (type[row] != proto::gen::entity_type::kEnderDragon) return kNone;
            part = behind - 1;
            return row;
        }
        return kNone;
    }
    // The row of the entity in slot `s`, kNone if the slot is free. For side tables keyed by slot.
    u32 by_slot(u32 s) const { return s < slot_dense_.size() ? slot_dense_[s] : kNone; }
    // Slots ever handed out, the seats among them: seats() at the least.
    u32 slot_count() const { return static_cast<u32>(slot_dense_.size()); }
    // The row of the entity that has this UUID (EntityLookup.getEntity), kNone if none here has: a hash and a look or
    // two, whatever it is of - and from the first that is asked, a little for every entity that is made (identity.hpp).
    // A player that is out of the level for now (flag::kGone) is found.
    u32 find(const Uuid& id);
    bool keeps_uuids() const { return by_uuid_.kept(); }  // whether an entity that is made is entered for find() just now
    // Entity.setUUID, of one that was made a moment ago and that nobody has been shown.
    void set_uuid(u32 ei, const Uuid& id);

    // ---- synchronized data (SynchedEntityData): a write that changes the value marks it dirty,
    // and the tracker sends dirty values to everyone who sees the entity.
    void set_shared_flag(u32 ei, u32 bit, bool on) {
        const u8 v = static_cast<u8>(on ? shared_flags[ei] | (1u << bit) : shared_flags[ei] & ~(1u << bit));
        if (v != shared_flags[ei]) {
            shared_flags[ei] = v;
            dirty[ei] |= 1u << proto::gen::entity_data::entity::kSharedFlags;
        }
    }
    void set_pose(u32 ei, u8 v) {
        if (v != pose[ei]) {
            pose[ei] = v;
            dirty[ei] |= 1u << proto::gen::entity_data::entity::kPose;
        }
    }
    void set_living_flags(u32 ei, u8 v) {
        if (v != living_flags[ei]) {
            living_flags[ei] = v;
            dirty[ei] |= 1u << proto::gen::entity_data::living_entity::kLivingEntityFlags;
        }
    }
    void set_skin_parts(u32 ei, u8 v) {
        if (v != skin_parts[ei]) {
            skin_parts[ei] = v;
            dirty[ei] |= 1u << proto::gen::entity_data::avatar::kPlayerModeCustomisation;
        }
    }
    void set_main_hand(u32 ei, u8 v) {
        if (v != main_hand[ei]) {
            main_hand[ei] = v;
            dirty[ei] |= 1u << proto::gen::entity_data::avatar::kPlayerMainHand;
        }
    }
    void set_no_gravity(u32 ei, bool on) {
        if (on != ((flags[ei] & flag::kNoGravity) != 0)) {
            flags[ei] ^= flag::kNoGravity;
            dirty[ei] |= 1u << proto::gen::entity_data::entity::kNoGravity;
        }
    }
    // PrimedTnt.setFuse: ticks until it explodes.
    void set_fuse(u32 ei, i32 v) {
        if (v != fuse[ei]) {
            fuse[ei] = v;
            dirty[ei] |= 1u << proto::gen::entity_data::primed_tnt::kFuse;
        }
    }
    // ExperienceOrb.setValue: the points one orb of it is worth (DATA_VALUE). The one synchronized number of its
    // kind, as a primed TNT's fuse is of its own: it has that column.
    void set_orb_value(u32 ei, i32 v) {
        if (v != fuse[ei]) {
            fuse[ei] = v;
            dirty[ei] |= 1u << proto::gen::entity_data::experience_orb::kValue;
        }
    }
    // LivingEntity.getHealth: what was kept of it, or - nothing having touched it - what its type
    // is made with. (A player's is always kept: set as it joins.)
    float health(u32 ei) const {
        const Cold* c = cold(ei);
        if (c && c->health >= 0.0f) return c->health;
        const u8 supplier = attr::kSupplierOf[type[ei]];
        return supplier == attr::kNoSupplier ? 0.0f : static_cast<float>(attr::kBase[supplier][attr::kMaxHealth]);
    }
    // Entity.getMaxAirSupply / getAirSupply / setAirSupply (DATA_AIR_SUPPLY_ID: told to the
    // entity's own client and nobody else - the tracker says why).
    static i32 max_air_of(u32 kind) {
        const u32 most = proto::gen::damage::kEntity[kind].max_air;
        return most ? static_cast<i32>(most) : 300;  // (what does not live: Entity's)
    }
    i32 max_air(u32 ei) const { return max_air_of(type[ei]); }
    i32 air(u32 ei) const {
        const Cold* c = cold(ei);
        return c && c->air != kFullAir ? static_cast<i32>(c->air) : max_air(ei);
    }
    void set_air(u32 ei, i32 v) {
        if (v == air(ei)) return;
        make_cold(ei).air = v;
        dirty[ei] |= 1u << proto::gen::entity_data::entity::kAirSupply;
    }
    // Entity.getTicksFrozen / setTicksFrozen: how long it has been freezing (DATA_TICKS_FROZEN).
    i32 frozen(u32 ei) const {
        const Cold* c = cold(ei);
        return c ? c->ticks_frozen : 0;
    }
    void set_frozen(u32 ei, i32 v) {
        if (v == frozen(ei)) return;
        make_cold(ei).ticks_frozen = v;
        dirty[ei] |= 1u << proto::gen::entity_data::entity::kTicksFrozen;
    }
    // LivingEntity.setHealth, the value as it is to be (the game clamps it: server/entities/damage.cpp):
    // kept with what a tag said of the entity, and its viewers told (DATA_HEALTH_ID).
    void set_health(u32 ei, float v) {
        Cold& c = make_cold(ei);
        if (v != c.health) {
            c.health = v;
            dirty[ei] |= 1u << proto::gen::entity_data::living_entity::kHealth;
        }
    }
    // LivingEntity.getAbsorptionAmount / internalSetAbsorptionAmount, the value as it is to be
    // (the game clamps it). A player's is synchronized data; another entity's is a field.
    float absorption(u32 ei) const {
        const Cold* c = cold(ei);
        return c ? c->absorption : 0.0f;
    }
    void set_absorption(u32 ei, float v) {
        if (v == absorption(ei)) return;
        make_cold(ei).absorption = v;
        if (ei < players_) dirty[ei] |= 1u << proto::gen::entity_data::player::kPlayerAbsorption;
    }
    // Player.getScore / setScore (DATA_SCORE_ID): what its death screen shows.
    i32 score(u32 ei) const {
        const Cold* c = cold(ei);
        return c ? c->score : 0;
    }
    void set_score(u32 ei, i32 v) {
        if (v == score(ei)) return;
        make_cold(ei).score = v;
        dirty[ei] |= 1u << proto::gen::entity_data::player::kScore;
    }
    // Player.setShoulderParrotLeft (`side` 0), setShoulderParrotRight: `v`, a Parrot.Variant's id and one, or 0.
    void set_shoulder_parrot(u32 ei, u32 side, u8 v) {
        static_assert(proto::gen::entity_data::player::kShoulderParrotRight ==
                      proto::gen::entity_data::player::kShoulderParrotLeft + 1);
        const Cold* c = cold(ei);
        if (v == (c ? c->shoulder_parrot[side] : 0)) return;
        make_cold(ei).shoulder_parrot[side] = v;
        dirty[ei] |= 1u << (proto::gen::entity_data::player::kShoulderParrotLeft + side);
    }
    // LivingEntity.getArrowCount / setArrowCount: the arrows that stick in it, as whoever sees it is shown them.
    u32 arrow_count(u32 ei) const {
        const Cold* c = cold(ei);
        return c ? c->arrows : 0;
    }
    void set_arrow_count(u32 ei, u32 count) {
        if (count == arrow_count(ei)) return;
        make_cold(ei).arrows = static_cast<u8>(count > 255 ? 255 : count);
        dirty[ei] |= 1u << proto::gen::entity_data::living_entity::kArrowCount;
    }
    // ...and getStingerCount / setStingerCount.
    void set_stinger_count(u32 ei, u32 count) {
        const Cold* c = cold(ei);
        if (count == (c ? c->stingers : 0u)) return;
        make_cold(ei).stingers = static_cast<u8>(count > 255 ? 255 : count);
        dirty[ei] |= 1u << proto::gen::entity_data::living_entity::kStingerCount;
    }
    // What a monster shows - cold::kAggressive ... - and the synchronized value the bit is told with (`data`: an
    // accessor of its class), where it is another than it was.
    bool monster(u32 ei, u16 bit) const {
        const Cold* c = cold(ei);
        return c && (c->monster & bit);
    }
    void set_monster(u32 ei, u16 bit, bool on, u32 data) {
        if (monster(ei, bit) == on) return;
        Cold& c = make_cold(ei);
        c.monster = static_cast<u16>(on ? c.monster | bit : c.monster & ~bit);
        dirty[ei] |= 1u << data;
    }
    // A synchronized value of its classes that no field of Cold is for (gen::shown: a wolf's collar, whether a ghast is about to
    // shoot), by its accessor (gen::entity_data): what it is, and SynchedEntityData.set - whoever sees it is told, where it is
    // another. A value that is a reference to an entity is its UUID, or nobody.
    static const proto::gen::shown::Value& shown_value(u32 of_type, u32 data) {
        const proto::gen::shown::Of& of = proto::gen::shown::kOf[of_type];
        const proto::gen::shown::Value* v = proto::gen::shown::kValues + of.first;
        for (u32 i = 1; i < of.count && v->accessor != data; ++i) ++v;
        DCHECK(of.count != 0 && v->accessor == data);
        return *v;
    }
    i64 shown(u32 ei, u32 data) const {
        const auto& v = shown_value(type[ei], data);
        const Cold* c = cold(ei);
        return c && !c->shown.empty() ? c->shown[v.at] : v.standard;
    }
    std::vector<i64>& make_shown(u32 ei) {
        std::vector<i64>& words = make_cold(ei).shown;
        if (words.empty()) {
            const proto::gen::shown::Of& of = proto::gen::shown::kOf[type[ei]];
            words.assign(of.words, 0);
            for (u32 i = 0; i < of.count; ++i) {
                const auto& v = proto::gen::shown::kValues[of.first + i];
                words[v.at] = v.standard;
            }
        }
        return words;
    }
    // True: it is another than it was.
    bool set_shown(u32 ei, u32 data, i64 now) {
        if (shown(ei, data) == now) return false;
        make_shown(ei)[shown_value(type[ei], data).at] = now;
        dirty[ei] |= 1u << data;
        return true;
    }
    bool shown_flag(u32 ei, u32 data, u32 flag_bit) const { return (shown(ei, data) & flag_bit) != 0; }
    bool set_shown_flag(u32 ei, u32 data, u32 flag_bit, bool on) {
        const i64 was = shown(ei, data);
        return set_shown(ei, data, on ? was | flag_bit : was & ~static_cast<i64>(flag_bit));
    }
    bool shown_uuid(u32 ei, u32 data, Uuid& who) const {
        const auto& v = shown_value(type[ei], data);
        const Cold* c = cold(ei);
        if (!c || c->shown.empty() || !c->shown[v.at]) return false;
        who = {static_cast<u64>(c->shown[v.at + 1u]), static_cast<u64>(c->shown[v.at + 2u])};
        return true;
    }
    bool set_shown_uuid(u32 ei, u32 data, const Uuid* who) {
        Uuid had{};
        const bool some = shown_uuid(ei, data, had);
        if (who ? some && had == *who : !some) return false;
        i64* const at = make_shown(ei).data() + shown_value(type[ei], data).at;
        at[0] = who != nullptr, at[1] = who ? static_cast<i64>(who->hi) : 0, at[2] = who ? static_cast<i64>(who->lo) : 0;
        dirty[ei] |= 1u << data;
        return true;
    }
    // A state its class shows as one synchronized value (an armadillo's ARMADILLO_STATE), and the accessor it is told with.
    u8 state(u32 ei) const {
        const Cold* c = cold(ei);
        return c ? c->state : 0;
    }
    void set_state(u32 ei, u8 state_now, u32 data) {
        if (state(ei) == state_now) return;
        make_cold(ei).state = state_now;
        dirty[ei] |= 1u << data;
    }
    // Horse.setTypeVariant, Llama.setVariant; Llama.setStrength, which says how much it carries.
    void set_horse_variant(u32 ei, i32 v) {
        const Cold* c = cold(ei);
        if ((c ? c->horse_variant : 0) == v) return;
        make_cold(ei).horse_variant = v;
        dirty[ei] |= 1u << (is_llama(type[ei]) ? proto::gen::entity_data::llama::kVariant
                                               : proto::gen::entity_data::horse::kIdTypeVariant);
    }
    i32 llama_strength(u32 ei) const {
        const Cold* c = cold(ei);
        return c ? c->llama_strength : 0;
    }
    void set_llama_strength(u32 ei, i32 v) {
        if (llama_strength(ei) == v) return;
        make_cold(ei).llama_strength = v;
        dirty[ei] |= 1u << proto::gen::entity_data::llama::kStrength;
    }
    // AbstractHorse.getFlag / setFlag, of DATA_ID_FLAGS: one of horse::k*. (Asked of several: any of them.)
    bool horse_flag(u32 ei, u8 of) const {
        const Cold* c = cold(ei);
        return c && (c->horse & of) != 0;
    }
    void set_horse_flag(u32 ei, u8 of, bool on) {
        if (horse_flag(ei, of) == on) return;
        make_cold(ei).horse ^= of;
        dirty[ei] |= 1u << proto::gen::entity_data::abstract_horse::kIdFlags;
    }
    // Of what may be tame: a flag of tame::k*, and whose it is (nobody's: a Ref that is none).
    bool tame_flag(u32 ei, u8 of) const {
        const Cold* c = cold(ei);
        return c && (c->tame & of) != 0;
    }
    void set_tame_flag(u32 ei, u8 of, bool on) {
        if (tame_flag(ei, of) == on) return;
        make_cold(ei).tame ^= of;
        dirty[ei] |= 1u << proto::gen::entity_data::tamable_animal::kFlags;
    }
    void set_owner(u32 ei, const Ref& who) {
        const Cold* had = cold(ei);
        if (!(had && had->owner.some) && !who.some) return;
        const bool same = had && had->owner.some == who.some && had->owner.id == who.id;
        make_cold(ei).owner = who.some ? who : Ref{};
        if (!same) dirty[ei] |= 1u << proto::gen::entity_data::tamable_animal::kOwneruuid;
    }
    // The game time a camel's pose changed at, below nought while it lies (Camel.resetLastPoseChangeTick).
    i64 last_pose_tick(u32 ei) const {
        const Cold* c = cold(ei);
        return c ? c->last_pose_tick : 0;
    }
    void set_last_pose_tick(u32 ei, i64 tick) {
        if (last_pose_tick(ei) == tick) return;
        make_cold(ei).last_pose_tick = tick;
        dirty[ei] |= 1u << proto::gen::entity_data::camel::kLastPoseChangeTick;
    }
    // The face of a block a shulker sits on (Shulker.getAttachFace / setAttachFace): a Direction.
    u32 attach(u32 ei) const {
        const Cold* c = cold(ei);
        return c ? c->attach : 0;
    }
    void set_attach(u32 ei, u32 face) {
        if (attach(ei) == face) return;
        make_cold(ei).attach = static_cast<u8>(face);
        dirty[ei] |= 1u << proto::gen::entity_data::shulker::kAttachFace;
    }
    // The block an enderman carries (Enderman.getCarriedBlock / setCarriedBlock): a block state, 0 for none.
    u32 carried(u32 ei) const {
        const Cold* c = cold(ei);
        return c ? c->carried : 0;
    }
    void set_carried(u32 ei, u32 carried_state) {
        if (carried(ei) == carried_state) return;
        make_cold(ei).carried = carried_state;
        dirty[ei] |= 1u << proto::gen::entity_data::enderman::kCarryState;
    }
    // What a frog's tongue is out for (Frog.getTongueTarget / setTongueTarget / eraseTongueTarget): a network id, 0 for
    // nothing.
    i32 tongue_target(u32 ei) const {
        const Cold* c = cold(ei);
        return c ? c->tongue_target : 0;
    }
    void set_tongue_target(u32 ei, i32 id) {
        if (tongue_target(ei) == id) return;
        make_cold(ei).tongue_target = id;
        dirty[ei] |= 1u << proto::gen::entity_data::frog::kTongueTarget;
    }
    // A creaking's: whether it stands still, is after somebody, falls to pieces (creaking::k*) - and the block its heart is,
    // which nothing takes from it again (Creaking.setHomePos).
    bool creaking(u32 ei, u8 of) const {
        const Cold* c = cold(ei);
        return c && (c->state & of) != 0;
    }
    void set_creaking(u32 ei, u8 of, bool on) {
        if (creaking(ei, of) == on) return;
        make_cold(ei).state ^= of;
        namespace ed = proto::gen::entity_data::creaking;
        dirty[ei] |= 1u << (of == creaking::kFrozen   ? ed::kCanMove
                            : of == creaking::kActive ? ed::kIsActive
                                                      : ed::kIsTearingDown);
    }
    void set_creaking_home(u32 ei, const i32 (&at)[3]) {
        Cold& c = make_cold(ei);
        if ((c.state & creaking::kHasHome) && c.home_pos[0] == at[0] && c.home_pos[1] == at[1] && c.home_pos[2] == at[2]) return;
        c.state |= creaking::kHasHome;
        for (u32 i = 0; i < 3; ++i) c.home_pos[i] = at[i];
        dirty[ei] |= 1u << proto::gen::entity_data::creaking::kHomePos;
    }
    // LivingEntity.getSleepingPos / setSleepingPos / clearSleepingPos: the bed it sleeps in, if it sleeps.
    bool sleeping(u32 ei) const {
        const Cold* c = cold(ei);
        return c && (c->bits & cold::kSleeping);
    }
    u64 sleeping_pos(u32 ei) const { return cold(ei)->sleeping_pos; }
    void set_sleeping_pos(u32 ei, bool asleep, u64 packed = 0) {
        if (!asleep && !sleeping(ei)) return;
        Cold& c = make_cold(ei);
        if (asleep && (c.bits & cold::kSleeping) && c.sleeping_pos == packed) return;
        c.bits = static_cast<u16>(asleep ? c.bits | cold::kSleeping : c.bits & ~cold::kSleeping);
        c.sleeping_pos = packed;
        dirty[ei] |= 1u << proto::gen::entity_data::living_entity::kSleepingPos;
    }
    // ---- what is ridden (server/entities/vehicles.cpp and boats.cpp, minecarts.cpp; server/mobs/mounts.cpp, mob_horse.cpp)
    // VehicleEntity.setHurtTime, setHurtDir, setDamage.
    void set_hurt_time(u32 ei, i32 v) { set_hull(ei, &Hull::hurt, v, proto::gen::entity_data::vehicle_entity::kIdHurt); }
    void set_hurt_dir(u32 ei, i32 v) { set_hull(ei, &Hull::hurt_dir, v, proto::gen::entity_data::vehicle_entity::kIdHurtdir); }
    void set_damage(u32 ei, float v) { set_hull(ei, &Hull::damage, v, proto::gen::entity_data::vehicle_entity::kIdDamage); }
    // AbstractBoat.setPaddleState, setBubbleTime.
    void set_paddles(u32 ei, bool left, bool right) {
        namespace boat = proto::gen::entity_data::abstract_boat;
        if (hull(ei).paddles[0] != left) hulls.make(slot[ei]).paddles[0] = left, dirty[ei] |= 1u << boat::kIdPaddleLeft;
        if (hull(ei).paddles[1] != right) hulls.make(slot[ei]).paddles[1] = right, dirty[ei] |= 1u << boat::kIdPaddleRight;
    }
    void set_bubble_time(u32 ei, i32 v) {
        set_hull(ei, &Hull::bubble_time, v, proto::gen::entity_data::abstract_boat::kIdBubbleTime);
    }
    // AbstractMinecart.setCustomDisplayBlockState, setDisplayOffset; MinecartFurnace.setHasFuel; MinecartCommandBlock's command
    // and what it last answered.
    void set_display_block(u32 ei, u32 block) {
        set_hull(ei, &Hull::display_block, block, proto::gen::entity_data::abstract_minecart::kIdCustomDisplayBlock);
    }
    void set_display_offset(u32 ei, i32 v) {
        hulls.make(slot[ei]).offset_set = true;
        set_hull(ei, &Hull::display_offset, v, proto::gen::entity_data::abstract_minecart::kIdDisplayOffset);
    }
    void set_cart_fuel(u32 ei, bool on) { set_hull(ei, &Hull::fuel, on, proto::gen::entity_data::minecart_furnace::kIdFuel); }
    void set_cart_command(u32 ei, std::vector<u8> text) {
        set_hull(ei, &Hull::command, std::move(text), proto::gen::entity_data::minecart_command_block::kIdCommandName);
    }
    void set_cart_output(u32 ei, std::vector<u8> component) {
        set_hull(ei, &Hull::last_output, std::move(component), proto::gen::entity_data::minecart_command_block::kIdLastOutput);
    }
    // ItemBasedSteering's boost time, of a pig and a strider; the bits of entity::mount, and the value each is told with.
    void set_boost_time(u32 ei, i32 v) {
        const Cold* c = cold(ei);
        if ((c ? c->boost_time : 0) == v) return;
        make_cold(ei).boost_time = v;
        static_assert(proto::gen::entity_data::pig::kBoostTime == proto::gen::entity_data::strider::kBoostTime);
        dirty[ei] |= 1u << proto::gen::entity_data::pig::kBoostTime;
    }
    bool mount_bit(u32 ei, u8 bit) const {
        const Cold* c = cold(ei);
        return c && (c->mount & bit);
    }
    void set_mount_bit(u32 ei, u8 bit, bool on) {
        if (mount_bit(ei, bit) == on) return;
        make_cold(ei).mount ^= bit;
        dirty[ei] |= 1u << (bit == mount::kDash          ? proto::gen::entity_data::camel::kDash
                            : bit == mount::kSuffocating ? proto::gen::entity_data::strider::kSuffocating
                                                         : proto::gen::entity_data::abstract_chested_horse::kIdChest);
    }
    // The stack an item entity is (ItemEntity.setItem). Always dirty: vanilla compares the
    // objects, and a stack that was set is never the one that was there.
    void set_item(u32 ei, item::ItemStack v) {
        item[ei] = std::move(v);
        dirty[ei] |= 1u << proto::gen::entity_data::item_entity::kItem;
    }

    // ---- what flies (Projectile; server/entities/projectiles.cpp keeps the rest of it)
    // ThrowableItemProjectile.setItem: the stack a snowball, an egg, a pearl is shown as (DATA_ITEM_STACK) - in the
    // column an item entity's stack has, and as that always dirty. An arrow keeps the stack it is picked up as
    // there, which nobody is told.
    void set_thrown_item(u32 ei, item::ItemStack v) {
        item[ei] = std::move(v);
        dirty[ei] |= 1u << proto::gen::entity_data::throwable_item_projectile::kItemStack;
    }
    // AbstractArrow.ID_FLAGS (shot::kCritical, kNoPhysics) and IN_GROUND (shot::kInGround here): shot_flags.
    void set_arrow_flag(u32 ei, u8 bit, bool on) {
        const u8 v = static_cast<u8>(on ? shot_flags[ei] | bit : shot_flags[ei] & ~bit);
        if (v == shot_flags[ei]) return;
        shot_flags[ei] = v;
        dirty[ei] |= 1u << (bit == shot::kInGround  ? proto::gen::entity_data::abstract_arrow::kInGround
                            : bit == shot::kAtAngle ? proto::gen::entity_data::firework_rocket_entity::kShotAtAngle
                                                    : proto::gen::entity_data::abstract_arrow::kIdFlags);
    }
    // FireworkRocketEntity.DATA_ATTACHED_TO_TARGET: the id of whom it is attached to, and one (0: nobody) - in the column a
    // fuse has.
    void set_attached_to(u32 ei, u32 id) {
        fuse[ei] = static_cast<i32>(id + 1);
        dirty[ei] |= 1u << proto::gen::entity_data::firework_rocket_entity::kAttachedToTarget;
    }
    // FishingHook's: DATA_HOOKED_ENTITY - the id of whom it is in, and one (0: nobody), in the column a fuse has - and
    // DATA_BITING.
    void set_hooked(u32 ei, i32 id_and_one) {
        if (id_and_one == fuse[ei]) return;
        fuse[ei] = id_and_one;
        dirty[ei] |= 1u << proto::gen::entity_data::fishing_hook::kHookedEntity;
    }
    bool biting(u32 ei) const { return (shot_flags[ei] & shot::kBiting) != 0; }
    void set_biting(u32 ei, bool on) {
        if (on == biting(ei)) return;
        shot_flags[ei] ^= shot::kBiting;
        dirty[ei] |= 1u << proto::gen::entity_data::fishing_hook::kBiting;
    }
    // WitherSkull's: DATA_DANGEROUS.
    bool dangerous(u32 ei) const { return (shot_flags[ei] & shot::kDangerous) != 0; }
    void set_dangerous(u32 ei, bool on) {
        if (on == dangerous(ei)) return;
        shot_flags[ei] ^= shot::kDangerous;
        dirty[ei] |= 1u << proto::gen::entity_data::wither_skull::kDangerous;
    }
    // Arrow.ID_EFFECT_COLOR: the colour of the potion it carries, -1 for none - in the column a fuse has.
    void set_arrow_color(u32 ei, i32 v) {
        if (v != fuse[ei]) {
            fuse[ei] = v;
            dirty[ei] |= 1u << proto::gen::entity_data::arrow::kIdEffectColor;
        }
    }
    // ThrownTrident.ID_LOYALTY - how hard it is drawn back to its owner, 0 to 127 - and ID_FOIL, whether it shines: in the column
    // a fuse has, the second as the bit behind the first.
    static constexpr i32 kTridentFoil = 0x100;
    i32 trident_loyalty(u32 ei) const { return fuse[ei] & 0x7F; }
    bool trident_foil(u32 ei) const { return (fuse[ei] & kTridentFoil) != 0; }
    void set_trident(u32 ei, i32 loyalty, bool foil) {
        namespace data = proto::gen::entity_data::thrown_trident;
        if (loyalty != trident_loyalty(ei)) dirty[ei] |= 1u << data::kIdLoyalty;
        if (foil != trident_foil(ei)) dirty[ei] |= 1u << data::kIdFoil;
        fuse[ei] = (loyalty & 0x7F) | (foil ? kTridentFoil : 0);
    }
    // AbstractArrow.PIERCE_LEVEL: how many more it goes through behind the first it hits - in the column a falling block's state
    // has. (A byte: what a tag says of it may be less than nought.)
    i32 arrow_pierce(u32 ei) const { return static_cast<i8>(block_state[ei]); }
    void set_arrow_pierce(u32 ei, i8 v) {
        if (static_cast<u8>(v) == block_state[ei]) return;
        block_state[ei] = static_cast<u8>(v);
        dirty[ei] |= 1u << proto::gen::entity_data::abstract_arrow::kPierceLevel;
    }
    // AreaEffectCloud's: DATA_RADIUS - in the column a fuse has, as the bits of the float -, DATA_WAITING, DATA_PARTICLE
    // (always dirty: a particle with options has no equals, and one that is set is never the one that was there).
    static constexpr float kCloudRadius = 3.0f;  // DEFAULT_RADIUS: what a client assumes
    float cloud_radius(u32 ei) const { return std::bit_cast<float>(fuse[ei]); }
    void set_cloud_radius(u32 ei, float v) {
        if (v == cloud_radius(ei)) return;
        fuse[ei] = std::bit_cast<i32>(v);
        dirty[ei] |= 1u << proto::gen::entity_data::area_effect_cloud::kRadius;
    }
    bool cloud_waits(u32 ei) const { return (shot_flags[ei] & shot::kWaiting) != 0; }
    void set_cloud_waits(u32 ei, bool on) {
        if (on == cloud_waits(ei)) return;
        shot_flags[ei] ^= shot::kWaiting;
        dirty[ei] |= 1u << proto::gen::entity_data::area_effect_cloud::kWaiting;
    }
    void set_cloud_particle(u32 ei, std::vector<u8> wire) {
        make_cold(ei).particle = std::move(wire);
        dirty[ei] |= 1u << proto::gen::entity_data::area_effect_cloud::kParticle;
    }
    // Projectile.owner, as the handle of who it is (0: nobody, or nobody that is here) - in the column a falling
    // block's start has: what its add_entity carries as `data` is that entity's id while it is there.
    Handle shot_owner(u32 ei) const { return start_pos[ei]; }
    void set_shot_owner(u32 ei, Handle owner) { start_pos[ei] = owner; }

    // ---- what hangs on a block (BlockAttachedEntity, HangingEntity; server/entities/hanging.cpp keeps the rest of it)
    // HangingEntity.DATA_DIRECTION, a Direction by its number, in the column an arrow's flags have; and the block it is in
    // (BlockAttachedEntity.pos) as the wire packs one, in the one a falling block's start has. Its add_entity carries both.
    u32 hung_dir(u32 ei) const { return shot_flags[ei]; }
    u64 hung_at(u32 ei) const { return start_pos[ei]; }
    void set_hung(u32 ei, u64 packed, u32 dir) {
        start_pos[ei] = packed;
        if (shot_flags[ei] == dir) return;
        shot_flags[ei] = static_cast<u8>(dir);
        dirty[ei] |= 1u << proto::gen::entity_data::hanging_entity::kDirection;
    }
    // ItemFrame.setItem: always dirty, as an item entity's is (ItemStack has no equals) - but of none where there was none
    // (ItemStack.EMPTY is one object). And setRotation: 0..7, eighths of a turn, in the column a fuse has.
    void set_framed(u32 ei, item::ItemStack v) {
        if (v.empty() && item[ei].empty()) return;
        item[ei] = std::move(v);
        dirty[ei] |= 1u << proto::gen::entity_data::item_frame::kItem;
    }
    void set_framed_turn(u32 ei, i32 v) {
        if (v == fuse[ei]) return;
        fuse[ei] = v;
        dirty[ei] |= 1u << proto::gen::entity_data::item_frame::kRotation;
    }
    // Painting.setVariant: which picture it is (reg::painting_variant), in the same column.
    void set_painting(u32 ei, u32 variant) {
        if (static_cast<i32>(variant) == fuse[ei]) return;
        fuse[ei] = static_cast<i32>(variant);
        dirty[ei] |= 1u << proto::gen::entity_data::painting::kPaintingVariant;
    }
    // Cushion.setColor, in that column too.
    void set_cushion(u32 ei, u32 color) {
        if (static_cast<i32>(color) == fuse[ei]) return;
        fuse[ei] = static_cast<i32>(color);
        dirty[ei] |= 1u << proto::gen::entity_data::cushion::kColor;
    }

    // ---- an end crystal (server/end/crystals.cpp)
    // EndCrystal.setBeamTarget: the block its beam goes to, as the wire packs one, or none - in the column a falling
    // block's start has. And setShowBottom.
    bool crystal_beam(u32 ei, u64& packed) const {
        packed = start_pos[ei];
        return (shot_flags[ei] & crystal::kBeam) != 0;
    }
    void set_crystal_beam(u32 ei, bool some, u64 packed = 0) {
        if (!some) packed = 0;
        if (((shot_flags[ei] & crystal::kBeam) != 0) == some && start_pos[ei] == packed) return;
        shot_flags[ei] = static_cast<u8>(some ? shot_flags[ei] | crystal::kBeam : shot_flags[ei] & ~crystal::kBeam);
        start_pos[ei] = packed;
        dirty[ei] |= 1u << proto::gen::entity_data::end_crystal::kBeamTarget;
    }
    bool crystal_bottom(u32 ei) const { return !(shot_flags[ei] & crystal::kNoBottom); }
    void set_crystal_bottom(u32 ei, bool shown) {
        if (crystal_bottom(ei) == shown) return;
        shot_flags[ei] ^= crystal::kNoBottom;
        dirty[ei] |= 1u << proto::gen::entity_data::end_crystal::kShowBottom;
    }

    Columns columns() const { return {n_, players_, x, y, z, vx, vy, vz, yaw, pitch, head_yaw, flags, type, slot}; }

    // ---- columns, index = dense entity index. Read freely; write positions and rotations
    // directly, synchronized data through the setters above.
    double *x = nullptr, *y = nullptr, *z = nullptr;     // Entity.position
    double *vx = nullptr, *vy = nullptr, *vz = nullptr;  // Entity.deltaMovement, blocks per tick
    float *yaw = nullptr, *pitch = nullptr;              // yRot / xRot, degrees
    float* head_yaw = nullptr;                           // LivingEntity.yHeadRot
    u16* flags = nullptr;                                // flag::*
    u16* type = nullptr;                                 // entity_type registry id
    u32* slot = nullptr;                                 // stable id (see top)
    u32* dirty = nullptr;                                // synchronized data to send: bit = accessor id
    u8* shared_flags = nullptr;                          // Entity.DATA_SHARED_FLAGS_ID
    u8* pose = nullptr;                                  // Entity.DATA_POSE
    u8* living_flags = nullptr;                          // living_flag::*: LivingEntity.DATA_LIVING_ENTITY_FLAGS
    u8* skin_parts = nullptr;                            // Avatar.DATA_PLAYER_MODE_CUSTOMISATION (players)
    u8* main_hand = nullptr;                             // Avatar.DATA_PLAYER_MAIN_HAND (players)
    item::ItemStack* item = nullptr;                     // ItemEntity.DATA_ITEM (item entities); change the count in place
                                                         // where vanilla does, anything else through set_item()
    i32* fuse = nullptr;                                 // PrimedTnt.DATA_FUSE_ID (primed TNT): 4 bytes a row for one kind,
                                                         // against a lookup per TNT and tick in the tracker's encode pass.
                                                         // Of an experience orb: ExperienceOrb.DATA_VALUE (set_orb_value);
                                                         // of a cloud its radius (cloud_radius); of a trident its loyalty
                                                         // and whether it shines (set_trident);
                                                         // of a frame how what it holds is turned, of a painting which it is
    u16* block_state = nullptr;                          // FallingBlockEntity.blockState: what its add_entity carries as `data`
                                                         // Of an arrow: its pierce level (arrow_pierce)
    u64* start_pos = nullptr;                            // FallingBlockEntity.DATA_START_POS as the wire packs a BlockPos;
                                                         // 0 is BlockPos.ZERO, its default. Written once, when it is made
                                                         // (what flies: who shot it, written again when that is found; an
                                                         // end crystal: where its beam goes, whenever it turns; what
                                                         // hangs: the block it is in, set_hung)
    u8* shot_flags = nullptr;                            // shot::k*: an arrow's two flags and whether it is in the ground;
                                                         // whether a cloud waits (an end crystal: crystal::k*; what
                                                         // hangs: the way it faces, hung_dir)
    Uuid* uuid = nullptr;                                // cold: only read when the entity is shown to someone, or looked
                                                         // for (find); written by create and set_uuid alone

  private:
    template <class F>
    void each_column(F&& f) {
        f(x), f(y), f(z), f(vx), f(vy), f(vz), f(yaw), f(pitch), f(head_yaw);
        f(flags), f(type), f(slot), f(dirty), f(shared_flags), f(pose), f(living_flags), f(skin_parts), f(main_hand), f(item),
            f(fuse), f(uuid);
        f(block_state), f(start_pos), f(shot_flags);
    }
    template <class V>
    void set_hull(u32 ei, V Hull::* of, V v, u32 data) {
        if (hull(ei).*of == v) return;
        hulls.make(slot[ei]).*of = std::move(v);
        dirty[ei] |= 1u << data;
    }
    void grow(u32 cap);
    void move_row(u32 from, u32 to, Moves& moved);
    void clear_row(u32 i);
    void enter_uuid(const Uuid& id, u32 s);
    u32 take_run();
    void new_slot();

    u32 n_ = 0, players_ = 0, cap_ = 0;
    u32 seats_, most_, dimension_;
    std::vector<u32> slot_dense_;  // slot -> dense index, kNone while free
    // slot -> the handle of what is in it, or of what comes into it next: another generation's from when it was freed. (Whole, so
    // that a handle is made by one load, and held against by one comparison.)
    std::vector<Handle> handle_of_slot_;
    // The freed slots from seats_ up (a seat is never among them), a list from the one that was freed first.
    struct Rest {
        u32 next = kNone, since = 0;  // clock_ms
    };
    std::vector<Rest> rests_;  // slot -> where it is on that list, while it is
    u32 first_free_ = kNone, last_free_ = kNone, free_ = 0;
    // The nines of dragons that are gone, by their first slot, the one that was freed first in front - a list of their own, for
    // one of them is only ever another dragon's - and how many nines there are in all, resting or not.
    struct Run {
        u32 first, since;  // clock_ms
    };
    std::vector<Run> resting_runs_;
    u32 dragon_runs_ = 0;
    std::vector<Cold> cold_;
    std::vector<u32> cold_of_slot_, cold_free_;  // slot -> index into cold_ + 1, 0 for none
    UuidIndex by_uuid_;                          // what find() asks, kept while somebody does
};

}  // namespace entity
