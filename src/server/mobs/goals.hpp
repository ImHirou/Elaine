// SPDX-License-Identifier: GPL-3.0-or-later
// A mob's goals: a kind of goal (a class of net.minecraft.world.entity.ai.goal) as plain functions over a
// tick of its mob and a state of its own. docs/conventions/mob-ai.md, "Goals are rows", is the rule of this
// file: a mob type's goals are generated rows (gen::mobs::kRows), a kind is entered once here (kGoalOps), and
// the selector (ai/selector.hpp) does not know who entered a row.
//
// The functions are vanilla's methods: can_use (canUse - asked last, because it draws), can_continue
// (canContinueToUse; none: can_use), start, stop, tick. `state`: the goal object's fields, a POD that is
// zeroed when the mind is made. A goal does through the game what anything does through the game
// (mob-ai.md, "What a goal may do"), and after what may make or remove an entity asks for its row again.
#pragma once

#include <array>
#include <type_traits>
#include <utility>

#include "ai/brain.hpp"
#include "ai/navigation.hpp"
#include "ai/random_pos.hpp"
#include "ai/selector.hpp"
#include "server/game.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace server {

namespace mobs = proto::gen::mobs;

// One mob's tick, to its mind: the game, whose mind it is, and what it reads of its body (ai::Self).
struct Game::MobTick {
    Game& g;
    u32 slot;
    u32 row;  // of this tick's entity: rows move (after anything that may create or remove an entity: by_slot again)
    ai::Mind& mind;
    const mobs::Mob& type;
    ai::Self self;
    ai::NavEnv env;
    // Sensing: whom it was last asked whether it sees, by slot, and the answer - for this tick (Game::sees).
    u32 seen_slot = ~0u;
    bool seen = false;
    // Its Brain, of a mob whose class makes one (server/mobs/behaviors.hpp), and the rows it is of.
    ai::Brain* brain = nullptr;
    const ai::BrainDef* def = nullptr;
    // Mob.getNavigation, Mob.getMoveControl: whose navigation and move control a goal asks to go somewhere - those of what it
    // sits on, where it steers that ("if (getControlledVehicle() instanceof Mob riding) return riding.getNavigation()"), else
    // its own - and who it is that walks then. (Asked each time: who steers may change in the middle of a thought.)
    ALWAYS_INLINE ai::Mind& way() const { return UNLIKELY(row != kNone && g.ents_.mounted(row)) ? g.way_of(*this) : mind; }
    ALWAYS_INLINE const ai::Self& goer() const {
        return UNLIKELY(row != kNone && g.ents_.mounted(row)) ? g.goer_of(*this) : self;
    }
    // Entity.getFluidJumpThreshold, by where its eyes are now: no deeper than this a fluid is shallow to it.
    ALWAYS_INLINE double jump_threshold() const {
        return phys::fluid_jump_threshold(self.eye_height, proto::gen::physics::kEntity[mind.type].shallow_to_eyes);
    }
    // Entity.distanceToSqr(entity), from where it is in its tick
    ALWAYS_INLINE double distance_sqr(u32 other) const {
        const double dx = self.x - g.ents_.x[other], dy = self.y - g.ents_.y[other], dz = self.z - g.ents_.z[other];
        return dx * dx + dy * dy + dz * dz;
    }
    // RandomSource of the mob: the game's generator, in the form vanilla draws.
    u32 next_int(u32 bound) { return g.random_int(bound); }
    float next_float() { return g.random_float(); }
    double next_double() { return g.random_double(); }
    ai::Random random() {
        return {&g, [](void* game, u32 bound) { return static_cast<Game*>(game)->random_int(bound); },
                [](void* game) { return static_cast<Game*>(game)->random_float(); },
                [](void* game) { return static_cast<Game*>(game)->random_double(); }};
    }
};

// EntityGetter.getNearestPlayer(conditions, mob, x, y, z): of the players `selector` takes and the conditions
// allow, the nearest to (x, y, z) - the first of two as near. kNone: there is none.
template <class Selector>
u32 Game::nearest_player(const MobTick& t, const Targeting& how, double x, double y, double z, Selector&& selector) {
    u32 found = kNone;
    double best = -1.0;
    const auto look = [&](u32 pi) {
        // (The selector first, as TargetingConditions has it: it is the cheap question here too.)
        if (!selector(pi) || !can_target(t, pi, how)) return;
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        const double d = dx * dx + dy * dy + dz * dz;
        if (best == -1.0 || d < best) best = d, found = pi;
    };
    // Within a range of 32 blocks or less, whoever may be taken is among the players near the mob's chunk.
    if (how.range > 0.0 && how.range <= 32.0) {
        for (const u32 pi : players_near(chunk_of(t.self.x), chunk_of(t.self.z)).players) look(pi);
    } else {
        const u32 np = static_cast<u32>(players_.size());
        for (u32 pi = 0; pi < np; ++pi) look(pi);
    }
    return found;
}
// ServerEntityGetter.getNearestEntity(getEntitiesOfClass(<class>, area), conditions, mob, x, y, z): of the living of
// these types whose boxes touch `area` and whom `selector` and the conditions take, the nearest to (x, y, z) -
// the first of two as near, as the grids hand them out. kNone: there is none.
template <class Selector>
u32 Game::nearest_of(const MobTick& t, std::span<const unsigned short> types, const world::Aabb& area, const Targeting& how,
                     double x, double y, double z, Selector&& selector) {
    if (LIKELY(count_of_types(types) == 0)) return kNone;
    return nearest_where(
        t,
        [types](u32 type) {
            bool of = false;
            for (const unsigned short one : types) of |= one == type;
            return of;
        },
        area, how, x, y, z, selector);
}
// ...and of a class that is most of what there is (Mob, LivingEntity): of whatever `of` takes, by its entity type - the
// players too, who are in the grid with the rest.
template <class Of, class Selector>
u32 Game::nearest_where(const MobTick& t, Of&& of, const world::Aabb& area, const Targeting& how, double x, double y, double z,
                        Selector&& selector) {
    u32 found = kNone;
    double best = -1.0;
    const auto look = [&](u32 slot) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone) return;
        if (!of(ents_.type[row]) || !world::intersects(area, box_of(row)) || !in_search(row, area)) return;
        if (!selector(row)) return;
        // (Farther than one that will do: nobody asks whether it is in sight.)
        const double dx = ents_.x[row] - x, dy = ents_.y[row] - y, dz = ents_.z[row] - z;
        const double d = dx * dx + dy * dy + dz * dz;
        if ((best == -1.0 || d < best) && can_target(t, row, how)) best = d, found = row;
    };
    const double reach = static_cast<double>(std::max(push_half_width_, still_half_width_));
    const i32 x0 = push_cell_of(area.min[0] - reach), z0 = push_cell_of(area.min[2] - reach);
    const i32 x1 = push_cell_of(area.max[0] + reach), z1 = push_cell_of(area.max[2] + reach);
    push_grid_.for_each(x0, z0, x1, z1, look);
    still_grid_.for_each(x0, z0, x1, z1, look);
    return found;
}

// RandomStrollGoal, and every class of it: where it wants to go (a RandomSwimmingGoal's class elsewhere keeps the same).
struct StrollState {
    double wanted[3];
    bool force_trigger;
};
// The fields of TemptGoal (goals_idle.cpp): a goal that is one begins with them.
struct TemptState {
    double p[3];    // px, py, pz: where the player stood as it began - and, of one that can be scared, last was six blocks off
    float rot[2];   // pRotX, pRotY: how they looked, of one that can be scared
    u64 player;     // the player it follows (an entity handle)
    i32 calm_down;  // calmDown: selector ticks until it may be tempted again
    bool running;
};
// BreedGoal, and every class of it (goals_animals.cpp).
struct BreedState {
    u64 partner;    // partner: an entity handle
    i32 love_time;  // loveTime
};
// ---- what a mob's classes keep beside its goals (Animal.inLove, Chicken.eggTime): plain data behind the mind,
// before the states of its rows, one behind the other for the ported classes of its type's chain (kOwnAt). Zeroed
// with the mind; what a class makes of it then is Game::mob_made.
struct AgeableOwn {       // AgeableMob
    u8 forced_age_timer;  // forcedAgeTimer: the forty ticks a baby that was fed sparkles for
    u8 age_lock_timer;    // ageLockParticleTimer: ...and one a golden dandelion was used on (and its cooldown)
};
struct AnimalOwn {    // Animal
    u64 love_until;   // inLove, as the pass over the entities in which it is over (the mind's kInLove says: look; passed_by)
    Uuid love_cause;  // loveCause: the player whose hand it was
    bool has_cause;
    bool love_ends;  // a tag gave it an age beside its love: it is in none once it has had a tick (Game::own_step)
    i32 love_below;  // inLove where a tag said it below nought, which is none and is not counted (the mind's kInLove is off)
};
struct ChickenOwn {  // Chicken
    u64 egg_at;      // eggTime, as the pass over the entities in which it lays; kNever while it is not counted (a baby, a jockey)
    u64 entered;     // ...and as it was when this was entered in laying_: it has waited since, if it is another (passed_by)
    i32 egg_time;    // ...and what was left of it when the count stopped
    bool jockey;     // isChickenJockey: a young zombie came on it (server/mobs/jockeys.cpp)
};
struct CreeperOwn {       // Creeper
    i32 swell;            // swell: how far its fuse has burnt (any int: a fall adds to it)
    i16 max_swell;        // maxSwell (`Fuse`): at which it goes off
    i8 radius;            // explosionRadius: a byte of its tag, and may be nought or less
    bool dropped_skulls;  // droppedSkulls: what it killed gave a head (Creeper.killedEntity) - not saved, as vanilla's
};
struct SkeletonOwn {     // AbstractSkeleton
    u8 attack_interval;  // RangedBowAttackGoal.attackIntervalMin, as reassessWeaponGoal last set it: by the difficulty then
};
// A ConversionTracker: Zombie's drowningTracker (what a husk's eyes under water count to) and its freezingTracker, Skeleton's
// freezingTracker. Whether it converts now is shown, and is the entity's (cold::kConverting; of a zombie that freezes
// cold::kFreezing).
struct ConversionOwn {
    i32 affliction;  // afflictionTime: the ticks it has been afflicted for; -1 after a tick that it was not
    i32 conversion;  // conversionTime: what is left of the conversion, while it converts
};
struct ZombieOwn {  // Zombie
    ConversionOwn drowns, freezes;
};
struct ArmadilloOwn {    // Armadillo
    i32 scute_time;      // scuteTime: the ticks of its mind until it sheds a scute
    i32 in_state_ticks;  // inStateTicks: the ticks it has had since ARMADILLO_STATE last changed (Cold::state has that)
};
// What NeutralMob keeps (an interface: the class that implements it has this first in its own state -
// Game::neutral_of): until when it is angry, and at whom.
struct NeutralOwn {
    i64 anger_end;  // persistentAngerEndTime: a game time; nought as it is made, -1 (NO_ANGER_END_TIME) once it is over
    u64 angry_row;  // persistentAngerTarget, as the entity it was when it was set (a handle: whose row is asked first)
    Uuid angry_at;  // ...and as what an EntityReference is: a UUID - "matches" is by it
    bool has_angry_at;
};
struct EndermanOwn {  // Enderman
    NeutralOwn anger;
    i32 target_change_time;  // targetChangeTime: the tick of its own in which it last had a target set
};
// The fields of TargetGoal and of the classes of it (goals_target.cpp; an enderman's own class of it begins with
// them: mob_enderman.cpp).
struct TargetState {
    u64 target;        // NearestAttackableTargetGoal.target: whom findTarget found (an entity handle)
    u64 target_mob;    // TargetGoal.targetMob (HurtByTargetGoal sets it)
    i32 unseen_ticks;  // unseenTicks
    i32 timestamp;     // HurtByTargetGoal.timestamp: the hit it last answered
    // (A DefendVillageTargetGoal's potentialTarget is `target`, and which of its lives that player was in, `timestamp`.)
};
struct EndermiteOwn {  // Endermite
    i32 life;          // life (`Lifetime`): the ticks it has lived while nothing kept it; at 2400 it is gone
};
struct ShulkerOwn {  // Shulker
    float peek;      // currentPeekAmount: how far it is open, which follows what it shows (DATA_PEEK_ID) a twentieth a tick
    float peek_o;    // currentPeekAmountO
};
struct SilverfishOwn {     // Silverfish
    i32 look_for_friends;  // friendsGoal.lookForFriends: the class tells its goal it was hurt (notifyHurt), so it is here
    bool merged;           // its MergeWithStoneGoal put it in a stone: it is discarded behind its tick (mob_after)
};
struct BlazeOwn {                 // Blaze
    float allowed_height_offset;  // allowedHeightOffset: how far above the eyes of whom it is after it may be and not rise
    i32 next_change;              // nextHeightOffsetChangeTick: the ticks of its mind until that is drawn again
};
struct ZombifiedPiglinOwn {  // ZombifiedPiglin
    NeutralOwn anger;
    i32 first_anger_sound_in;  // playFirstAngerSoundIn: the ticks of its mind until it is heard to be angry; 0: it was
    i32 until_next_alert;      // ticksUntilNextAlert: ...and until it next calls its kind to whom it is after
};
struct PolarBearOwn {  // PolarBear
    NeutralOwn anger;
    i32 warning_sound_ticks;  // warningSoundTicks: the ticks until it may be heard to warn again
};
struct IronGolemOwn {  // IronGolem (its attackAnimationTick and offerFlowerTick are counted for nobody on a server)
    NeutralOwn anger;
};
struct RaiderOwn {                  // Raider, and PatrollingMonster - of which nothing but a raider is
    proto::BlockPos patrol_target;  // patrolTarget, where it has one
    bool has_patrol_target;
    bool leader, patrolling;  // patrolLeader, patrolling
    bool can_join_raid;       // canJoinRaid
    // What a witch's two target goals keep in themselves, which its aiStep counts and sets (goals_raid.cpp: witch_goals_step):
    bool no_players;    // NearestAttackableWitchTargetGoal.canAttack, the other way round: true as it is made
    i32 heal_cooldown;  // NearestHealableRaiderTargetGoal.cooldown
    i32 wave;           // wave
    i32 raid;  // raid: the number of the one it is of (Raid::id); 0: null. One that nobody has: it was stopped (raids.hpp)
    i32 ticks_outside;  // ticksOutsideRaid
};
struct VindicatorOwn {  // Vindicator
    bool johnny;        // isJohnny
};
// The fields of the goals that a class has one of its own of, which is that and a question more - it begins with them:
// FollowParentGoal (goals_animals.cpp; BreedGoal's are above), PanicGoal and LookAtPlayerGoal (goals_idle.cpp), AvoidEntityGoal
// and FleeSunGoal (goals_attack.cpp; MeleeAttackGoal's are below).
struct FollowParentState {
    u64 parent;          // parent: an entity handle
    i32 time_to_recalc;  // timeToRecalcPath
};
struct PanicState {
    double pos[3];  // posX, posY, posZ
    bool running;   // isRunning
};
struct AvoidState {
    ai::Path* path;  // path: from canUse to start
    u64 to_avoid;    // toAvoid: an entity handle
};
struct LookAtState {
    u64 look_at;    // lookAt: an entity handle
    i32 look_time;  // lookTime
};
struct FleeSunState {
    double wanted[3];
};
// The fields of MoveToBlockGoal (goals_blocks.cpp): a goal that is one begins with them.
struct MoveToBlockState {
    proto::BlockPos at;  // blockPos: the block it goes to
    i32 next_start;      // nextStartTick: the selector's looks until it searches again
    i32 try_ticks;       // tryTicks: up while it is on its way, down while it is there
    i32 max_stay;        // maxStayTicks
    bool reached;        // reachedTarget
};
// The fields of MeleeAttackGoal and of RangedAttackGoal (goals_attack.cpp): a goal that is one begins with them.
struct MeleeState {
    ai::Path* path;       // path: from canUse to start
    double pathed[3];     // pathedTargetX, Y, Z: where the target was when the way to it was last asked for
    i64 last_can_use;     // lastCanUseCheck
    i32 until_recalc;     // ticksUntilNextPathRecalculation
    i32 until_attack;     // ticksUntilNextAttack
    i32 raise_arm_ticks;  // ZombieAttackGoal.raiseArmTicks
};
struct RangedState {
    u64 target;        // target: whom canUse last found it after (an entity handle), kept while its way is walked
    i32 attack_time1;  // attackTime + 1: -1 as it is made
    i32 see_time;      // seeTime
    // What its last search for a way found: it asks for one with every tick in which it goes on, and where it cannot get to its
    // target that would be a look at all it can reach, each time (nav_move_to_entity_again).
    ai::NavAsked asked;
};
struct HorseOwn {        // AbstractHorse
    i32 eating_counter;  // eatingCounter: the ticks it has grazed for (that it does is shown: Cold::horse)
    i32 stand_counter;   // standCounter: the ticks it stays on its hind legs for
    i32 mouth_counter;   // mouthCounter: the ticks its mouth has been open for
    i32 gallop_sounds;   // gallopSoundCounter: the steps it has taken with somebody on it
    float stand_anim;    // standAnim, and what it was a tick ago (standAnimO): how far up it is, which its rider's seat goes by
    float stand_anim_o;
    Uuid owner;  // owner: who tamed it
    bool has_owner;
};
struct SkeletonHorseOwn {  // SkeletonHorse
    i32 trap_time;         // trapTime: the ticks it has waited for somebody
    bool trap;             // isTrap: its SkeletonTrapGoal is there (Mind::absent)
};
struct LlamaOwn {      // Llama
    u64 caravan_head;  // caravanHead, caravanTail: the llama it walks behind, and the one behind it - handles; 0: none
    u64 caravan_tail;
    bool did_spit;  // didSpit
};
struct TraderLlamaOwn {  // TraderLlama
    i32 despawn_delay;   // despawnDelay
};
struct CreakingOwn {   // Creaking
    i32 invulnerable;  // invulnerabilityAnimationRemainingTicks: the ticks in which no more blows are felt
    i32 stuck;         // playerStuckCounter
};
struct HoglinOwn {          // Hoglin
    i32 time_in_overworld;  // timeInOverworld: the ticks of its mind it has been converting for; over 300 it is a zoglin
    bool cannot_be_hunted;  // cannotBeHunted: a tag's word, which it keeps (Hoglin.canBeHunted, which a piglin asks)
};
struct TamableOwn {   // TamableAnimal (whose it is, and whether it sits, are the entity's: Cold::owner, tame)
    bool water_free;  // its FollowOwnerGoal runs: "setPathfindingMalus(PathType.WATER, 0.0f)" (Game::malus_of)
};
// Which class keeps which of them: by the class's number, the struct above - or one of a family's own (server/mobs/own/).
template <u32 kNumber>
struct OwnOf {
    using type = void;  // (it keeps nothing)
};
#define MOBS_OWN(Class, Struct)                            \
    template <>                                            \
    struct OwnOf<proto::gen::mobs::kClass##Class.number> { \
        using type = Struct;                               \
    };
MOBS_OWN(AgeableMob, AgeableOwn)
MOBS_OWN(Animal, AnimalOwn)
MOBS_OWN(Chicken, ChickenOwn)
MOBS_OWN(Zombie, ZombieOwn)
MOBS_OWN(Creeper, CreeperOwn)
MOBS_OWN(AbstractSkeleton, SkeletonOwn)
MOBS_OWN(Skeleton, ConversionOwn)
MOBS_OWN(Armadillo, ArmadilloOwn)
MOBS_OWN(Enderman, EndermanOwn)
MOBS_OWN(Endermite, EndermiteOwn)
MOBS_OWN(Shulker, ShulkerOwn)
MOBS_OWN(Silverfish, SilverfishOwn)
MOBS_OWN(Blaze, BlazeOwn)
MOBS_OWN(ZombifiedPiglin, ZombifiedPiglinOwn)
MOBS_OWN(PolarBear, PolarBearOwn)
MOBS_OWN(IronGolem, IronGolemOwn)
MOBS_OWN(Raider, RaiderOwn)
MOBS_OWN(Vindicator, VindicatorOwn)
MOBS_OWN(AbstractHorse, HorseOwn)
MOBS_OWN(Hoglin, HoglinOwn)
MOBS_OWN(Creaking, CreakingOwn)
MOBS_OWN(SkeletonHorse, SkeletonHorseOwn)
MOBS_OWN(Llama, LlamaOwn)
MOBS_OWN(TraderLlama, TraderLlamaOwn)
MOBS_OWN(TamableAnimal, TamableOwn)

}  // namespace server

#include "server/mobs/own_states.hpp"

namespace server {

// Where a class's state is behind a mind: kOwnAt[the type's row of mobs::kMobs][the class's number], and under kClassCount where
// they all end - where its Brain is, if its class makes one, and behind that the rows' states (Layout: server/mobs/mobs.cpp).
template <usize... kNumbers>
constexpr auto own_places(std::index_sequence<kNumbers...>) {
    constexpr auto size = []<class T>(std::type_identity<T>) -> u16 {
        if constexpr (std::is_void_v<T>)
            return 0;
        else
            return static_cast<u16>((sizeof(T) + 7u) & ~7u);
    };
    constexpr u16 sizes[] = {size(std::type_identity<typename OwnOf<kNumbers>::type>{})...};
    std::array<std::array<u16, mobs::kClassCount + 1>, std::size(mobs::kMobs)> at{};
    for (usize mob = 0; mob < std::size(mobs::kMobs); ++mob) {
        u16 end = 0;
        for (u32 place = mobs::kMaxChain; place-- > 0;) {  // (the outermost class's first)
            const u32 cls = mobs::kChain[mob][place];
            if (cls == mobs::kNoClass) continue;
            at[mob][cls] = end;
            end = static_cast<u16>(end + sizes[cls]);
        }
        at[mob][mobs::kClassCount] = end;
    }
    return at;
}
inline constexpr auto kOwnAt = own_places(std::make_index_sequence<mobs::kClassCount>{});
constexpr u32 own_end(u32 mob) { return kOwnAt[mob][mobs::kClassCount]; }
template <class T>
ALWAYS_INLINE T& own(ai::Mind& mind, mobs::Class cls) {
    return *reinterpret_cast<T*>(mind.state() + kOwnAt[mobs::kMobOf[mind.type]][cls.number]);
}
template <class T>
ALWAYS_INLINE const T& own(const ai::Mind& mind, mobs::Class cls) {
    return own<T>(const_cast<ai::Mind&>(mind), cls);
}
// What a class keeps that is more than plain data ends with its mind (Game::end_mind, ~Game): the stacks one carries, whose
// components item::Patches counts the holders of.
void end_own(ai::Mind& mind);
// Whether a mind is one of a type that has this class in its chain.
ALWAYS_INLINE bool is_a(const ai::Mind& mind, mobs::ClassMask cls) {
    return (mobs::kMobs[mobs::kMobOf[mind.type]].classes & cls) != 0;
}

// Entity.distanceToSqr: (x, y, z), of the mob whose tick it is; (entity), of any two.
ALWAYS_INLINE double distance_sqr(const ai::Self& self, double x, double y, double z) {
    const double dx = self.x - x, dy = self.y - y, dz = self.z - z;
    return dx * dx + dy * dy + dz * dz;
}
ALWAYS_INLINE double distance_sqr(const ai::Self& self, const double at[3]) { return distance_sqr(self, at[0], at[1], at[2]); }
ALWAYS_INLINE double distance_sqr(const entity::Store& ents, u32 from, u32 to) {
    const double dx = ents.x[from] - ents.x[to], dy = ents.y[from] - ents.y[to], dz = ents.z[from] - ents.z[to];
    return dx * dx + dy * dy + dz * dz;
}
// Entity.blockPosition, of the mob whose tick it is and of anybody; and GlobalPos.pos.
ALWAYS_INLINE proto::BlockPos block_position(const ai::Self& self) {
    return {proto::floor_int(self.x), proto::floor_int(self.y), proto::floor_int(self.z)};
}
ALWAYS_INLINE proto::BlockPos block_position(const entity::Store& ents, u32 row) {
    return {proto::floor_int(ents.x[row]), proto::floor_int(ents.y[row]), proto::floor_int(ents.z[row])};
}
ALWAYS_INLINE proto::BlockPos block_of(const ai::Place& place) { return {place.pos[0], place.pos[1], place.pos[2]}; }
// Vec3i.closerToCenterThan(position, distance)
ALWAYS_INLINE bool closer_to_center(proto::BlockPos p, const ai::Self& self, double distance) {
    const double dx = static_cast<double>(p.x) + 0.5 - self.x, dy = static_cast<double>(p.y) + 0.5 - self.y,
                 dz = static_cast<double>(p.z) + 0.5 - self.z;
    return dx * dx + dy * dy + dz * dz < distance * distance;
}

// Animal.isFood: the item is of its class's tag (gen::mobs::Mob::food).
inline bool is_food(const mobs::Mob& mob, u32 item) { return mobs::wants(mob.food, item); }

// Whether an entity type is in one of the tables' short lists (gen::mobs::kRaiders, kIllagers) - or in the set of a tag.
constexpr bool listed(std::span<const unsigned short> types, u32 type) {
    bool in = false;
    for (const unsigned short t : types) in |= t == type;
    return in;
}
template <class Set>
    requires requires(Set set) { proto::gen::tag::has(set, 0u); }
bool listed(Set set, u32 id) {
    return proto::gen::tag::has(set, id);
}

struct GoalOps {
    using Row = mobs::GoalRow;
    bool (*can_use)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    bool (*can_continue)(Game::MobTick& t, const Row& row, void* state) = nullptr;  // none: can_use
    void (*start)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    void (*stop)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    void (*tick)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    u16 state_size = 0;
    // What making the goal does to its mob (a FloatGoal: "mob.getNavigation().setCanFloat(true)").
    void (*made)(ai::Mind& mind, const Row& row) = nullptr;
};
// Whom a goal of a family takes and nobody else (its `selector`: a word of the family's SELECTORS): `bool kSelectFn<word>(t,
// who)`, asked of a type the row names - by a NearestAttackableTargetGoal, a NonTameRandomTargetGoal, an AvoidEntityGoal, a
// LookAtPlayerGoal; and of who hurt it by a HurtByTargetGoal (toIgnoreDamage: whose hit it does not let be).
#define MOBS_DECLARE_SELECTOR(word) bool kSelectFn##word(const Game::MobTick& t, u32 who);
MOBS_SELECTORS(MOBS_DECLARE_SELECTOR)
#undef MOBS_DECLARE_SELECTOR
bool named_select(const Game::MobTick& t, u32 select, u32 who);  // (by GoalRow::select, which is not 0)

// By kind (gen::mobs::kGoal*). A kind that is left out has no functions, and its rows never run.
extern const GoalOps kGoalOps[mobs::kGoalKinds];
// ...and by name, which is how one is entered: `constinit const GoalOps kGoalOpsFloat = {.can_use = ..., };` in the file that has
// its functions (constinit: the table above is made of them as the program starts). A kind that no file has does not link.
#define MOBS_DECLARE_GOAL(id) extern const GoalOps kGoalOps##id;
#define MOBS_NO_GOAL(id)
MOBS_GOALS(MOBS_DECLARE_GOAL, MOBS_NO_GOAL)
#undef MOBS_DECLARE_GOAL
#undef MOBS_NO_GOAL

// The fields of the first goal of a kind that a mob's goal selector has, for the class that keeps the goal in a field of its own
// and tells it something ("this.randomStrollGoal.trigger()": a StrollState's force_trigger). Null: it has none.
void* goal_state(ai::Mind& mind, u32 kind);

// What a class of MoveToBlockGoal says of itself (goals_blocks.cpp). isValidTarget is two questions: `wanted`, of the
// block alone - it is asked of the palettes of whole sections before a block is looked at -, and `fits`, of what is
// about it (none: nothing more).
struct BlockGoal {
    bool (*wanted)(world::BlockState state);
    bool (*fits)(Game::MobTick& t, proto::BlockPos pos) = nullptr;
    i32 range = 0;          // searchRange: a block less than that to each side
    i32 level_start = 0;    // verticalSearchStart (verticalSearchRange is the row's: GoalRow::n)
    double accepted = 1.0;  // acceptedDistance
    i32 recalculate = 40;   // shouldRecalculatePath: every so many ticks on its way it asks for its way anew
    bool itself = false;    // getMoveToTarget: the block, and not the cell above it
    i32 wait = 0;           // nextStartTick: the looks until it searches again, where they are not drawn
};

// DoorBlock.isWoodenDoor: a door a hand opens (goals_doors.cpp).
bool wooden_door(world::BlockState state);

// The goals, by family (a friend of the game: what a goal reads is the game's).
struct Goals {
    using Row = mobs::GoalRow;
    using T = Game::MobTick;
    static float walk_value(void* ctx, proto::BlockPos pos);
    static bool steered(const T& t);
    static ai::PosAsk pos_ask(T& t);
    static void looks_along(const ai::Self& self, double out[3]);  // Entity.getViewVector(0.0f) (flying.cpp)
    static bool fly_about(T& t, StrollState& s, bool (*position)(T& t, double out[3]));  // WaterAvoidingRandomFlyingGoal...
    static bool flown_position(T& t, double out[3]);                                     // ...and its getPosition
    // Mob.lookAt(entity, max, max), of one whose eyes the target's are (xd, yd, zd) from: it turns itself, by no more than that
    // each way (goals_attack.cpp).
    static void look_at(double xd, double yd, double zd, float max, float& its_yaw, float& its_pitch);
    // ---- goals_idle.cpp: what a mob does that is after nothing
    static bool float_can_use(T& t, const Row& row, void* state);
    static void float_tick(T& t, const Row& row, void* state);
    static void float_made(ai::Mind& mind, const Row& row);
    static bool look_for_water(T& t, bool wide, proto::BlockPos& found, i32 reach = 5);
    static bool should_panic(const T& t, const Row& row);
    static bool panic_can_use(T& t, const Row& row, void* state);
    static bool panic_can_continue(T& t, const Row& row, void* state);
    static void panic_start(T& t, const Row& row, void* state);
    static void panic_stop(T& t, const Row& row, void* state);
    static bool tempt_can_use(T& t, const Row& row, void* state);
    static bool tempt_keeps_still(T& t, TemptState& s);
    static void tempt_start(T& t, const Row& row, void* state);
    static void tempt_stop(T& t, const Row& row, void* state);
    static void tempt_tick(T& t, const Row& row, void* state);
    static bool stroll_can_use(T& t, const Row& row, void* state);
    static bool random_stroll_can_use(T& t, const Row& row, void* state);
    static bool random_swim_can_use(T& t, const Row& row, void* state);  // (RandomSwimmingGoal.canUse)
    static bool towards_home_can_use(T& t, const Row& row, void* state);
    static bool towards_home_can_continue(T& t, const Row& row, void* state);
    static bool stroll_can_continue(T& t, const Row& row, void* state);
    static void stroll_start(T& t, const Row& row, void* state);
    static void stroll_stop(T& t, const Row& row, void* state);
    static u32 whom_to_look_at(T& t, const Row& row);  // LookAtPlayerGoal.canUse, behind its draw: the nearest; kNone, nobody
    static bool look_at_player_can_use(T& t, const Row& row, void* state);
    static bool look_at_player_can_continue(T& t, const Row& row, void* state);
    static void look_at_player_start(T& t, const Row& row, void* state);
    static void look_at_player_stop(T& t, const Row& row, void* state);
    static void look_at_player_tick(T& t, const Row& row, void* state);
    static bool look_around_can_use(T& t, const Row& row, void* state);
    static bool look_around_can_continue(T& t, const Row& row, void* state);
    static void look_around_start(T& t, const Row& row, void* state);
    static void look_around_tick(T& t, const Row& row, void* state);
    // ---- goals_water.cpp: what swims
    static bool find_liquid_can_use(T& t, const Row& row, void* state);
    static void find_liquid_start(T& t, const Row& row, void* state);
    static bool breath_air_can_use(T& t, const Row& row, void* state);
    static void breath_air_start(T& t, const Row& row, void* state);
    static void breath_air_tick(T& t, const Row& row, void* state);
    // ---- goals_animals.cpp: what an animal does for being one
    static bool breed_can_use(T& t, const Row& row, void* state);
    static bool breed_can_continue(T& t, const Row& row, void* state);
    static void breed_stop(T& t, const Row& row, void* state);
    static void breed_tick(T& t, const Row& row, void* state);
    static bool follow_parent_can_use(T& t, const Row& row, void* state);
    static bool follow_parent_can_continue(T& t, const Row& row, void* state);
    static void follow_parent_start(T& t, const Row& row, void* state);
    static void follow_parent_stop(T& t, const Row& row, void* state);
    static void follow_parent_tick(T& t, const Row& row, void* state);
    static bool eat_block_can_use(T& t, const Row& row, void* state);
    static bool eat_block_can_continue(T& t, const Row& row, void* state);
    static void eat_block_start(T& t, const Row& row, void* state);
    static void eat_block_stop(T& t, const Row& row, void* state);
    static void eat_block_tick(T& t, const Row& row, void* state);
    static const u16 kBreedState, kFollowParentState, kEatBlockState;  // the sizes of their states (kGoalOps)
    // ---- goals_target.cpp: whom it is after (TargetGoal and the classes of it)
    static bool target_can_continue(T& t, const Row& row, void* state);
    static void target_stop(T& t, const Row& row, void* state);
    static bool nearest_target_can_use(T& t, const Row& row, void* state);
    static void nearest_target_start(T& t, const Row& row, void* state);
    static bool hurt_by_can_use(T& t, const Row& row, void* state);
    static void hurt_by_start(T& t, const Row& row, void* state);
    static bool spider_target_can_use(T& t, const Row& row, void* state);
    // ---- goals_attack.cpp: how it fights, and what it keeps away from
    static bool melee_can_use(T& t, const Row& row, void* state);
    static bool melee_not_used(T& t, void* state);
    static constexpr u16 kMeleeBytes = 56;  // kMeleeState, to a class of it whose file is a family's (constinit needs the number)
    static bool spider_attack_can_use(T& t, const Row& row, void* state);
    static bool melee_can_continue(T& t, const Row& row, void* state);
    static void melee_start(T& t, const Row& row, void* state);
    static void melee_stop(T& t, const Row& row, void* state);
    static bool melee_chase(T& t, const Row& row, void* state, u32& target);  // melee_tick, up to checkAndPerformAttack
    static void melee_tick(T& t, const Row& row, void* state);
    static bool spider_attack_can_continue(T& t, const Row& row, void* state);
    static bool swell_can_use(T& t, const Row& row, void* state);
    static void swell_start(T& t, const Row& row, void* state);
    static void swell_stop(T& t, const Row& row, void* state);
    static void swell_tick(T& t, const Row& row, void* state);
    static bool avoid_can_use(T& t, const Row& row, void* state);
    static bool avoid_not_used(T& t, void* state);
    static bool avoid_can_continue(T& t, const Row& row, void* state);
    static void avoid_start(T& t, const Row& row, void* state);
    static void avoid_stop(T& t, const Row& row, void* state);
    static void avoid_tick(T& t, const Row& row, void* state);
    static bool leap_can_use(T& t, const Row& row, void* state);
    static bool leap_can_continue(T& t, const Row& row, void* state);
    static void leap_start(T& t, const Row& row, void* state);
    static bool bow_can_use(T& t, const Row& row, void* state);
    static bool bow_can_continue(T& t, const Row& row, void* state);
    static void bow_start(T& t, const Row& row, void* state);
    static void bow_stop(T& t, const Row& row, void* state);
    static void bow_tick(T& t, const Row& row, void* state);
    static bool restrict_sun_can_use(T& t, const Row& row, void* state);
    static void restrict_sun_start(T& t, const Row& row, void* state);
    static void restrict_sun_stop(T& t, const Row& row, void* state);
    static bool set_wanted_pos(T& t, FleeSunState& s);  // FleeSunGoal.setWantedPos: a place to hide, drawn (getHidePos)
    static bool flee_sun_can_use(T& t, const Row& row, void* state);
    static bool flee_sun_can_continue(T& t, const Row& row, void* state);
    static void flee_sun_start(T& t, const Row& row, void* state);
    static bool ranged_can_use(T& t, const Row& row, void* state);
    static bool ranged_can_continue(T& t, const Row& row, void* state);
    static void ranged_stop(T& t, const Row& row, void* state);
    static void ranged_tick(T& t, const Row& row, void* state);
    // ...of one whose least and most interval are asked for each time, and that goes on walking where it can shoot (`stops`:
    // stopWhenInRange)
    static void ranged_tick_by(T& t, const Row& row, void* state, i32 least, i32 most, bool stops);
    static bool move_towards_can_use(T& t, const Row& row, void* state);
    static bool move_towards_can_continue(T& t, const Row& row, void* state);
    static void move_towards_start(T& t, const Row& row, void* state);
    static void move_towards_stop(T& t, const Row& row, void* state);
    static const u16 kTargetState, kMeleeState, kSwellState, kAvoidState, kLeapState, kBowState, kFleeSunState, kRangedState;
    static const u16 kMoveTowardsState;
    // ---- goals_idle.cpp: an iron golem's strolls (RandomStrollGoals: StrollState, and stroll_* beside these)
    static bool move_back_to_village_can_use(T& t, const Row& row, void* state);
    static bool golem_stroll_can_use(T& t, const Row& row, void* state);
    // ---- mob_iron_golem.cpp: an iron golem's own
    static bool defend_village_can_use(T& t, const Row& row, void* state);
    static void defend_village_start(T& t, const Row& row, void* state);
    static bool offer_flower_can_use(T& t, const Row& row, void* state);
    static bool offer_flower_can_continue(T& t, const Row& row, void* state);
    static void offer_flower_start(T& t, const Row& row, void* state);
    static void offer_flower_stop(T& t, const Row& row, void* state);
    static void offer_flower_tick(T& t, const Row& row, void* state);
    static const u16 kOfferFlowerState;
    // ---- mob_enderman.cpp: an enderman's own, and the goal of what is neutral
    static bool freeze_can_use(T& t, const Row& row, void* state);
    static void freeze_start(T& t, const Row& row, void* state);
    static void freeze_tick(T& t, const Row& row, void* state);
    static bool leave_block_can_use(T& t, const Row& row, void* state);
    static void leave_block_tick(T& t, const Row& row, void* state);
    static bool take_block_can_use(T& t, const Row& row, void* state);
    static void take_block_tick(T& t, const Row& row, void* state);
    static bool look_for_player_can_use(T& t, const Row& row, void* state);
    static bool look_for_player_can_continue(T& t, const Row& row, void* state);
    static void look_for_player_start(T& t, const Row& row, void* state);
    static void look_for_player_stop(T& t, const Row& row, void* state);
    static void look_for_player_tick(T& t, const Row& row, void* state);
    static bool reset_anger_can_use(T& t, const Row& row, void* state);
    static void reset_anger_start(T& t, const Row& row, void* state);
    static const u16 kResetAngerState;
    static bool anger_inducing(const T& t, u32 pi);
    static bool carries(const T& t, u32 who);  // Entity.hasIndirectPassenger
    static const u16 kFreezeState, kLookForPlayerState;
    // ---- mob_shulker.cpp: a shulker's own
    static bool shulker_attack_can_use(T& t, const Row& row, void* state);
    static void shulker_attack_start(T& t, const Row& row, void* state);
    static void shulker_attack_stop(T& t, const Row& row, void* state);
    static void shulker_attack_tick(T& t, const Row& row, void* state);
    static bool shulker_peek_can_use(T& t, const Row& row, void* state);
    static bool shulker_peek_can_continue(T& t, const Row& row, void* state);
    static void shulker_peek_start(T& t, const Row& row, void* state);
    static void shulker_peek_stop(T& t, const Row& row, void* state);
    static void shulker_peek_tick(T& t, const Row& row, void* state);
    static bool shulker_nearest_can_use(T& t, const Row& row, void* state);
    static bool shulker_defense_can_use(T& t, const Row& row, void* state);
    static const u16 kShulkerAttackState, kShulkerPeekState;
    // ---- goals_idle.cpp: what an endermite and a silverfish do beside the others
    static bool climb_snow_can_use(T& t, const Row& row, void* state);
    static void climb_snow_tick(T& t, const Row& row, void* state);
    // ---- mob_mites.cpp: a silverfish's own
    static bool wake_friends_can_use(T& t, const Row& row, void* state);
    static void wake_friends_tick(T& t, const Row& row, void* state);
    static bool merge_can_use(T& t, const Row& row, void* state);
    static bool merge_can_continue(T& t, const Row& row, void* state);
    static void merge_start(T& t, const Row& row, void* state);
    static const u16 kMergeState;
    // ---- mob_blaze.cpp: a blaze's own
    static bool blaze_attack_can_use(T& t, const Row& row, void* state);
    static void blaze_attack_start(T& t, const Row& row, void* state);
    static void blaze_attack_stop(T& t, const Row& row, void* state);
    static void blaze_attack_tick(T& t, const Row& row, void* state);
    static const u16 kBlazeAttackState;
    // ---- mob_polar_bear.cpp: a polar bear's own (its MeleeAttackGoal is goals_attack.cpp's, which asks the row's kind)
    static void polar_bear_attack(T& t, i32& until_attack, u32 target);
    static void polar_bear_hurt_by_start(T& t, const Row& row, void* state);
    static bool polar_bear_attack_players_can_use(T& t, const Row& row, void* state);
    // ---- goals_doors.cpp: a door it breaks down
    static bool break_door_can_use(T& t, const Row& row, void* state);
    static bool break_door_can_continue(T& t, const Row& row, void* state);
    static void break_door_start(T& t, const Row& row, void* state);
    static void break_door_stop(T& t, const Row& row, void* state);
    static void break_door_tick(T& t, const Row& row, void* state);
    static const u16 kBreakDoorState;
    // ...and one it opens: OpenDoorGoal, a raider's of it, and a vindicator's of breaking one, while there is a raid
    static bool raider_open_door_can_use(T& t, const Row& row, void* state);
    static bool open_door_can_continue(T& t, const Row& row, void* state);
    static void open_door_start(T& t, const Row& row, void* state);
    static void open_door_stop(T& t, const Row& row, void* state);
    static bool vindicator_break_door_can_use(T& t, const Row& row, void* state);
    static bool vindicator_break_door_can_continue(T& t, const Row& row, void* state);
    static void vindicator_break_door_start(T& t, const Row& row, void* state);
    static const u16 kOpenDoorState;
    // ---- goals_raid.cpp: what patrols and what raids (docs/conventions/raids.md)
    static bool patrol_can_use(T& t, const Row& row, void* state);
    static void patrol_tick(T& t, const Row& row, void* state);
    static bool banner_unwanted(const T& t);
    static bool banner_can_use(T& t, const Row& row, void* state);
    static bool banner_can_continue(T& t, const Row& row, void* state);
    static void banner_start(T& t, const Row& row, void* state);
    static void banner_stop(T& t, const Row& row, void* state);
    static void banner_tick(T& t, const Row& row, void* state);
    static bool to_raid_can_use(T& t, const Row& row, void* state);
    static bool to_raid_can_continue(T& t, const Row& row, void* state);
    static void to_raid_tick(T& t, const Row& row, void* state);
    static bool through_village_can_use(T& t, const Row& row, void* state);
    static bool through_village_can_continue(T& t, const Row& row, void* state);
    static void through_village_start(T& t, const Row& row, void* state);
    static void through_village_stop(T& t, const Row& row, void* state);
    static void through_village_tick(T& t, const Row& row, void* state);
    static bool celebrate_can_use(T& t, const Row& row, void* state);
    static void celebrate_start(T& t, const Row& row, void* state);
    static void celebrate_stop(T& t, const Row& row, void* state);
    static void celebrate_tick(T& t, const Row& row, void* state);
    static bool hold_ground_can_use(T& t, const Row& row, void* state);
    static void hold_ground_start(T& t, const Row& row, void* state);
    static void hold_ground_stop(T& t, const Row& row, void* state);
    static void hold_ground_tick(T& t, const Row& row, void* state);
    static bool heal_raider_can_use(T& t, const Row& row, void* state);
    static void heal_raider_start(T& t, const Row& row, void* state);
    static bool witch_attack_can_use(T& t, const Row& row, void* state);
    static const u16 kPatrolState, kBannerState, kToRaidState, kThroughVillageState;
    // ---- goals_village.cpp: from place to place of a village by night (a zombie)
    static bool move_through_village_can_use(T& t, const Row& row, void* state);
    static bool move_through_village_can_continue(T& t, const Row& row, void* state);
    static void move_through_village_start(T& t, const Row& row, void* state);
    static void move_through_village_stop(T& t, const Row& row, void* state);
    // ---- mob_vindicator.cpp: a vindicator's own, of one that is called Johnny
    static bool johnny_can_use(T& t, const Row& row, void* state);
    static void johnny_start(T& t, const Row& row, void* state);
    // ---- mob_horse.cpp: what is a horse (its MountPanicGoal is a PanicGoal: goals_idle.cpp, and Game::panicking counts it)
    static bool run_crazy_can_use(T& t, const Row& row, void* state);
    static bool run_crazy_can_continue(T& t, const Row& row, void* state);
    static void run_crazy_start(T& t, const Row& row, void* state);
    static void run_crazy_tick(T& t, const Row& row, void* state);
    static bool random_stand_can_use(T& t, const Row& row, void* state);
    static bool random_stand_can_continue(T& t, const Row& row, void* state);
    static void random_stand_start(T& t, const Row& row, void* state);
    static const u16 kRunCrazyState, kRandomStandState;
    static bool skeleton_trap_can_use(T& t, const Row& row, void* state);
    static void skeleton_trap_tick(T& t, const Row& row, void* state);
    // ---- mob_llama.cpp: a llama's (its goal of a wolf is a NearestAttackableTargetGoal: goals_target.cpp, which asks the kind)
    static bool llama_hurt_by_can_continue(T& t, const Row& row, void* state);
    static bool caravan_is_led(Game& g, u32 row, i32 counter);
    static bool caravan_can_use(T& t, const Row& row, void* state);
    static bool caravan_can_continue(T& t, const Row& row, void* state);
    static void caravan_stop(T& t, const Row& row, void* state);
    static void caravan_tick(T& t, const Row& row, void* state);
    static const u16 kCaravanState;
    static bool defend_trader_can_use(T& t, const Row& row, void* state);  // (a trader llama's)
    static void defend_trader_start(T& t, const Row& row, void* state);
    // ---- goals_blocks.cpp: MoveToBlockGoal, whose classes' functions end in these - and the zombies' own of it
    static i32 next_start_tick(T& t);
    static bool find_nearest_block(T& t, i32 levels, MoveToBlockState& s, const BlockGoal& goal);
    static bool move_to_block_can_use(T& t, i32 levels, MoveToBlockState& s, const BlockGoal& goal);
    static bool move_to_block_can_continue(T& t, const MoveToBlockState& s, const BlockGoal& goal);
    static void move_to_block_start(T& t, double speed, MoveToBlockState& s);
    static void move_to_block_tick(T& t, double speed, MoveToBlockState& s, const BlockGoal& goal);
    static bool block_goal_valid(T& t, const BlockGoal& goal, proto::BlockPos pos);
    static bool open_above(T& t, proto::BlockPos pos);
    static bool trample_can_use(T& t, const Row& row, void* state);
    static bool trample_can_continue(T& t, const Row& row, void* state);
    static void trample_start(T& t, const Row& row, void* state);
    static void trample_stop(T& t, const Row& row, void* state);
    static void trample_tick(T& t, const Row& row, void* state);
    static const u16 kTrampleState;
    // ...and a strider's, which wants to stand in lava
    static bool under_the_open(T& t, proto::BlockPos pos);
    static bool to_lava_can_use(T& t, const Row& row, void* state);
    static bool to_lava_can_continue(T& t, const Row& row, void* state);
    static void to_lava_start(T& t, const Row& row, void* state);
    static void to_lava_tick(T& t, const Row& row, void* state);
    // ---- goals_tame.cpp: what is tame (a NonTameRandomTargetGoal is a NearestAttackableTargetGoal, a TamableAnimalPanicGoal a
    // PanicGoal: their functions, with what is their own)
    static bool sit_can_use(T& t, const Row& row, void* state);
    static bool sit_can_continue(T& t, const Row& row, void* state);
    static void sit_start(T& t, const Row& row, void* state);
    static void sit_stop(T& t, const Row& row, void* state);
    static bool follow_owner_can_use(T& t, const Row& row, void* state);
    static bool follow_owner_can_continue(T& t, const Row& row, void* state);
    static void follow_owner_start(T& t, const Row& row, void* state);
    static void follow_owner_stop(T& t, const Row& row, void* state);
    static void follow_owner_tick(T& t, const Row& row, void* state);
    static void place_of(T& t, u64 who, double at[4]);
    static void wade(T& t, bool freely);
    static bool may_defend_owner(T& t, u32 target, u32 owner);
    static bool may_attack(T& t, u32 target);
    static bool owner_hurt_by_can_use(T& t, const Row& row, void* state);
    static void owner_hurt_by_start(T& t, const Row& row, void* state);
    static bool owner_hurt_can_use(T& t, const Row& row, void* state);
    static void owner_hurt_start(T& t, const Row& row, void* state);
    static bool non_tame_can_use(T& t, const Row& row, void* state);
    static bool non_tame_can_continue(T& t, const Row& row, void* state);
    static void tame_panic_tick(T& t, const Row& row, void* state);
    static const u16 kFollowOwnerState;
    // ---- goals_weapons.cpp: a crossbow, and a spear that is held out
    static bool crossbow_can_use(T& t, const Row& row, void* state);
    static bool crossbow_can_continue(T& t, const Row& row, void* state);
    static void crossbow_stop(T& t, const Row& row, void* state);
    static void crossbow_tick(T& t, const Row& row, void* state);
    static float charge_speed(const T& t);  // "getRootVehicle() instanceof Mob m ? m.chargeSpeedModifier() : 1.0f"
    // KineticWeapon.computeDamageUseDuration, of what is in its main hand; 0: that is no such weapon
    static i32 damage_use_duration(const T& t);
    static bool holds_kinetic(const T& t);  // "getMainHandItem().has(DataComponents.KINETIC_WEAPON)"
    static bool spear_can_use(T& t, const Row& row, void* state);
    static bool spear_can_continue(T& t, const Row& row, void* state);
    static void spear_start(T& t, const Row& row, void* state);
    static void spear_stop(T& t, const Row& row, void* state);
    static void spear_tick(T& t, const Row& row, void* state);
    static bool target_selected(const T& t, const Row& row, u32 other);  // goals_target.cpp: TargetingConditions.selector
};

}  // namespace server
