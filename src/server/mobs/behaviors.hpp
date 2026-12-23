// SPDX-License-Identifier: GPL-3.0-or-later
// A mob's Brain, the game's side of it: a kind of behaviour (a class of net.minecraft.world.entity.ai.behavior)
// and a kind of sensor (net.minecraft.world.entity.ai.sensing) as plain functions over a tick of their mob.
// docs/conventions/mob-ai.md, "The Brain", is the rule of this file: a brain's behaviours are generated rows
// (gen::mobs::kBehaviorRows), a kind is entered once here (kBehaviorOps), and the engine (ai/brain.hpp) knows
// neither who entered a row nor what a memory is of.
//
// The functions are vanilla's methods. Of a class of Behavior: can_start (checkExtraStartConditions - none: yes),
// start, can_still_use (canStillUse - none: no, which is Behavior's own), tick, stop. Of a one-shot
// (BehaviorBuilder.create): can_start is its trigger, and that is all of it. `state`: the object's fields, a POD
// that is zeroed when the brain is made; what it keeps on the heap `end` gives back, which is called of every row of a brain that
// is gone or made anew, begun or not. A behaviour does through the game what anything does through the game, and after what may
// make or remove an entity asks for its row again (mob-ai.md, "What a goal may do").
#pragma once

#include "server/mobs/goals.hpp"

namespace ai {
class JumpCandidates;  // ai/long_jump.hpp
}

namespace server {

struct BehaviorOps {
    using Row = mobs::BehaviorRow;
    bool (*can_start)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    void (*start)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    bool (*can_still_use)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    void (*tick)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    void (*stop)(Game::MobTick& t, const Row& row, void* state) = nullptr;
    u16 state_size = 0;
    void (*end)(void* state) = nullptr;
};
// By kind (gen::mobs::kBehavior*).
extern const BehaviorOps kBehaviorOps[mobs::kBehaviorKinds];
// ...and by name, which is how one is entered: `constinit const BehaviorOps kBehaviorOpsSwim = {.can_start = ..., };` in the file
// that has its functions (constinit: the table above is made of them as the program starts). A kind that no file has does not
// link.
#define MOBS_DECLARE_BEHAVIOR(id) extern const BehaviorOps kBehaviorOps##id;
#define MOBS_NO_BEHAVIOR(id)
MOBS_BEHAVIORS(MOBS_DECLARE_BEHAVIOR, MOBS_NO_BEHAVIOR)
#undef MOBS_DECLARE_BEHAVIOR
#undef MOBS_NO_BEHAVIOR
// What a family of mobs enters beside its behaviours (tools/mcgen/mobs/<family>.py), each a function by name in one of its files:
// - SENSORS: `void kSensorFn<id>(t)` - what the sensor's doTick does of its mob.
// - PREDICATES: `bool kPreFn<word>(t)` - what a BehaviorBuilder.triggerIf asks.
// - FINDERS: `u32 kFinderFn<word>(t)` - whom a StartAttacking takes: a row, kNone for nobody.
// - STOPS: `bool kStopFn<word>(t, target)` - whether a StopAttackingIfTargetInvalid lets one be that it may attack.
// - FORGETS: `bool kForgetFn<word>(t)` - whether an EraseMemoryIf forgets.
// - LOOKS: `bool kLookFn<word>(game, who)` - whether a SetEntityLookTarget looks at them.
#define MOBS_DECLARE_SENSOR(id) void kSensorFn##id(Game::MobTick& t);
#define MOBS_DECLARE_PRE(word) bool kPreFn##word(Game::MobTick& t);
#define MOBS_DECLARE_FINDER(word) u32 kFinderFn##word(Game::MobTick& t);
#define MOBS_DECLARE_STOP(word) bool kStopFn##word(Game::MobTick& t, u32 target);
#define MOBS_DECLARE_FORGET(word) bool kForgetFn##word(Game::MobTick& t);
#define MOBS_DECLARE_LOOK(word) bool kLookFn##word(const Game& g, u32 who);
MOBS_SENSORS(MOBS_DECLARE_SENSOR)
MOBS_PREDICATES(MOBS_DECLARE_PRE)
MOBS_FINDERS(MOBS_DECLARE_FINDER)
MOBS_STOPS(MOBS_DECLARE_STOP)
MOBS_FORGETS(MOBS_DECLARE_FORGET)
MOBS_LOOKS(MOBS_DECLARE_LOOK)
#undef MOBS_DECLARE_SENSOR
#undef MOBS_DECLARE_PRE
#undef MOBS_DECLARE_FINDER
#undef MOBS_DECLARE_STOP
#undef MOBS_DECLARE_FORGET
#undef MOBS_DECLARE_LOOK
// ...and by their number, behind the ones that are cases of a switch in the shared files.
bool named_pre(Game::MobTick& t, u32 pre);
u32 named_finder(Game::MobTick& t, i32 finder);
bool named_stop(Game::MobTick& t, i32 stop, u32 target);
bool named_forget(Game::MobTick& t, i32 forget);
bool named_look(const Game& g, i32 look, u32 who);

// The brain of a mob class, laid out (server/mobs/brains.cpp): which of gen::mobs::kBrains.
const ai::BrainDef& brain_def(u32 brain);
u32 brain_room(u32 brain);
// Where a mind's Brain is: behind what its classes keep. Null: its class makes none.
ALWAYS_INLINE ai::Brain* brain_of(ai::Mind& mind) {
    if (LIKELY(!(mind.bits & ai::kHasBrain))) return nullptr;
    return reinterpret_cast<ai::Brain*>(mind.state() + own_end(mobs::kMobOf[mind.type]));
}
ALWAYS_INLINE const ai::Brain* brain_of(const ai::Mind& mind) { return brain_of(const_cast<ai::Mind&>(mind)); }

// ---- the fields of the behaviour objects that have any
struct MoveToTargetState {  // MoveToTargetSink
    ai::Path* path;         // path: the navigation's, as it was when it was last looked at (null: none)
    proto::BlockPos last;   // lastTargetPos
    i32 cooldown;           // remainingCooldown
    float speed;            // speedModifier
    bool has_last;
};
struct LookSometimesState {  // SetEntityLookTargetSometimes.Ticker
    i32 until;               // ticksUntilNextStart
};
struct MakeLoveState {  // AnimalMakeLove
    i64 spawn_at;       // spawnChildAtTime
};
struct BallUpState {         // ArmadilloAi.ArmadilloBallUp
    i32 next_peek;           // nextPeekTimer
    bool danger_was_around;  // dangerWasAround
};
struct LongJumpState {  // LongJumpToRandomPos (a class of it begins with these: LongJumpToPreferredBlock)
    double from[3];     // initialPosition
    double jump[3];     // chosenJump, if has_jump
    i64 prepare_start;  // prepareJumpStart: the game time it chose in
    i32 tries;          // findJumpTries
    bool has_jump;
    bool more;  // jumpCandidates has some left (they are looked through in the tick it starts in: behaviors_jump.hpp)
};
struct RamState {         // RamTarget
    double direction[2];  // ramDirection: its x and its z (it has no y)
};
struct PrepareRamState {   // PrepareRamNearestTarget
    u64 target;            // ramCandidate, if has_candidate: its target...
    i64 reached_at;        // reachedRamPositionTimestamp, if has_reached: the game time it stood in its place in
    proto::BlockPos from;  // ...its startPosition...
    proto::BlockPos at;    // ...and its targetPosition: the block the target was in when it was chosen
    bool has_candidate, has_reached;
};
struct FindLandState {  // TryFindLand, TryFindLandNearLiquid, TryFindLiquid
    i64 next_ok;        // nextOkStartTime
};
struct CroakState {  // Croak
    i32 ticks;       // croakCounter
};
struct ShootTongueState {                           // ShootTongue
    enum Step : u8 { kMove, kCatch, kEat, kDone };  // ShootTongue.State
    i32 eat_timer;                                  // eatAnimationTimer
    i32 path_counter;                               // calculatePathCounter
    u8 step;                                        // state (read of one that runs only: start sets it)
};
struct PreferredJumpState {  // LongJumpToPreferredBlock
    LongJumpState jump;      // (its super's, first: Behaviors::long_jump_* are given this state)
    bool wants;              // currentlyWantingPreferredOnes
};

struct DoorState {  // InteractWithDoor
    i32 last[3];    // lastCheckedNode, if has_last
    i32 cooldown;   // remainingCooldown
    bool has_last;
};
struct StrollPoiState {  // StrollToPoi, StrollAroundPoi, StrollToPoiList
    i64 next_ok;         // nextOkStartTime
};

// The behaviours and the sensors, by family (a friend of the game: what they read is the game's).
struct Behaviors {
    using Row = mobs::BehaviorRow;
    using T = Game::MobTick;
    // ---- brains.cpp: what all of them ask of a brain
    static u32 type_of(const Game& g, u32 row) { return g.ents_.type[row]; }
    static ai::Tracker block_tracker(proto::BlockPos pos);
    static ai::Tracker place_tracker(const double pos[3]);
    static ai::Tracker entity_tracker(Game& g, u32 row, bool track_eye, bool target_eye = false);
    static u32 refresh(Game& g, ai::Tracker& tracker);
    static void current_position(Game& g, ai::Tracker& tracker, double out[3]);
    static proto::BlockPos current_block(Game& g, ai::Tracker& tracker);
    static bool visible_by(T& t, ai::Tracker& tracker);
    static void set_look_target(T& t, const ai::Tracker& tracker);
    static void set_walk_target(T& t, const ai::Tracker& tracker, float speed, i32 close_enough);
    static bool targetable(T& t, u32 target);
    static bool attackable(T& t, u32 target, bool line_of_sight = true);
    static bool visible_at(T& t, ai::EntityList& list, u32 i, u32 row);
    static bool visible_contains(T& t, u32 target);
    template <class Pred>
    static u32 visible_closest(T& t, Pred&& pred);
    static bool is_baby(const Game& g, u32 row);
    static bool brain_at(Game& g, u32 row, ai::Brain*& brain, const ai::BrainDef*& def);
    // ...and the sensors
    static void sense(T& t, u32 kind);
    static void sense_living(T& t);
    static void sense_players(T& t);
    static void sense_hurt_by(T& t);
    static void sense_tempting(T& t);
    static void sense_adult(T& t);
    static void sense_armadillo_scare(T& t);  // (mob_armadillo.cpp)
    // ---- behaviors_core.cpp: what moves and turns it, and what an animal does for being one
    static bool swim_can_start(T& t, const Row& row, void* state);
    static void swim_tick(T& t, const Row& row, void* state);
    static bool look_sink_can_still_use(T& t, const Row& row, void* state);
    static void look_sink_tick(T& t, const Row& row, void* state);
    static void look_sink_stop(T& t, const Row& row, void* state);
    static bool move_sink_can_start(T& t, const Row& row, void* state);
    static void move_sink_start(T& t, const Row& row, void* state);
    static bool move_sink_can_still_use(T& t, const Row& row, void* state);
    static void move_sink_tick(T& t, const Row& row, void* state);
    static void move_sink_stop(T& t, const Row& row, void* state);
    static bool cooldown_can_still_use(T& t, const Row& row, void* state);
    static void cooldown_tick(T& t, const Row& row, void* state);
    static void cooldown_stop(T& t, const Row& row, void* state);
    static bool look_sometimes_trigger(T& t, const Row& row, void* state);
    static void look_around_start(T& t, const Row& row, void* state);
    static bool stroll_trigger(T& t, const Row& row, void* state);
    static bool walk_to_look_trigger(T& t, const Row& row, void* state);
    static bool panic_can_start(T& t, const Row& row, void* state);
    static void panic_start(T& t, const Row& row, void* state);
    static bool panic_can_still_use(T& t, const Row& row, void* state);
    static void panic_tick(T& t, const Row& row, void* state);
    static void panic_stop(T& t, const Row& row, void* state);
    static bool can_mate(T& t, u32 partner);
    static u32 breed_partner(T& t, const Row& row);
    static void lock_gaze_and_walk(T& t, u32 partner, float speed, i32 close_enough);
    static bool make_love_can_start(T& t, const Row& row, void* state);
    static void make_love_start(T& t, const Row& row, void* state);
    static bool make_love_can_still_use(T& t, const Row& row, void* state);
    static void make_love_tick(T& t, const Row& row, void* state);
    static void make_love_stop(T& t, const Row& row, void* state);
    static bool tempt_can_still_use(T& t, const Row& row, void* state);
    static void tempt_tick(T& t, const Row& row, void* state);
    static void tempt_stop(T& t, const Row& row, void* state);
    static bool follow_adult_trigger(T& t, const Row& row, void* state);
    // ---- behaviors_weapons.cpp: a crossbow, and a spear that is held out
    static bool crossbow_can_start(T& t, const Row& row, void* state);
    static void crossbow_tick(T& t, const Row& row, void* state);
    static void crossbow_stop(T& t, const Row& row, void* state);
    static void strafe(T& t, float forwards, float right);  // MoveControl.strafe
    static bool able_to_stab(T& t);
    static i32 spear_status(const T& t);
    static bool spear_approach_can_start(T& t, const Row& row, void* state);
    static void spear_approach_start(T& t, const Row& row, void* state);
    static bool spear_approach_can_still_use(T& t, const Row& row, void* state);
    static void spear_approach_tick(T& t, const Row& row, void* state);
    static void spear_approach_stop(T& t, const Row& row, void* state);
    static bool spear_attack_can_start(T& t, const Row& row, void* state);
    static void spear_attack_start(T& t, const Row& row, void* state);
    static bool spear_attack_can_still_use(T& t, const Row& row, void* state);
    static void spear_attack_tick(T& t, const Row& row, void* state);
    static void spear_attack_stop(T& t, const Row& row, void* state);
    static bool spear_retreat_can_start(T& t, const Row& row, void* state);
    static void spear_retreat_start(T& t, const Row& row, void* state);
    static bool spear_retreat_can_still_use(T& t, const Row& row, void* state);
    static void spear_retreat_tick(T& t, const Row& row, void* state);
    static void spear_retreat_stop(T& t, const Row& row, void* state);
    // ---- behaviors_fight.cpp: whom it is after, and how it hits
    static u32 attack_target(T& t);  // ATTACK_TARGET, where that is still somebody; kNone: gone
    static bool start_attacking_trigger(T& t, const Row& row, void* state);
    static bool walk_to_attack_trigger(T& t, const Row& row, void* state);
    static bool melee_trigger(T& t, const Row& row, void* state);
    static bool stop_attacking_trigger(T& t, const Row& row, void* state);
    // ---- mob_armadillo.cpp: the inner classes of ArmadilloAi
    static void armadillo_panic_start(T& t, const Row& row, void* state);
    static bool armadillo_move_can_start(T& t, const Row& row, void* state);
    static bool ball_up_can_start(T& t, const Row& row, void* state);
    static void ball_up_start(T& t, const Row& row, void* state);
    static bool ball_up_can_still_use(T& t, const Row& row, void* state);
    static void ball_up_tick(T& t, const Row& row, void* state);
    static void ball_up_stop(T& t, const Row& row, void* state);
    static bool roll_out_trigger(T& t, const Row& row, void* state);
    // ---- mob_camel.cpp: the inner classes of CamelAi, and Camel.refuseToMove
    static bool refuses_to_move(T& t);
    static bool camel_panic_can_start(T& t, const Row& row, void* state);
    static void camel_panic_start(T& t, const Row& row, void* state);
    static bool random_sitting_can_start(T& t, const Row& row, void* state);
    static void random_sitting_start(T& t, const Row& row, void* state);
    // ---- behaviors_away.cpp: what a memory drives it from, and what makes it forget
    static ai::Remembered remember(Game& g, u32 row);
    static u32 refresh(Game& g, ai::Remembered& who);
    static bool become_passive_trigger(T& t, const Row& row, void* state);
    static bool walk_away_trigger(T& t, const Row& row, void* state);
    static bool erase_memory_trigger(T& t, const Row& row, void* state);
    // ---- mob_hoglins.cpp: HoglinSpecificSensor, and what HoglinAi asks and does of any hoglin's brain - its own, or that
    // of one it sees
    static void sense_hoglins(T& t);
    static bool much_further_than_target(const Game& g, u32 row, const ai::Brain& b, const ai::BrainDef& d, u32 other);
    static bool near_repellent(const T& t, proto::BlockPos pos);
    static bool nearest_repellent(const world::Dimension& blocks, proto::BlockPos origin, bool (*repels)(world::BlockState),
                                  proto::BlockPos& found);  // (...and a piglin's: another tag)
    static ai::Remembered nearest_to_flee(Game& g, u32 row, ai::Brain& b, const ai::BrainDef& d, u32 from);  // (likewise)
    static bool piglins_outnumber(const Game& g, u32 row, const ai::Brain& b, const ai::BrainDef& d);
    static void hoglin_avoids(Game& g, ai::Brain& b, const ai::BrainDef& d, const ai::Remembered& whom);
    static void hoglin_retreats(Game& g, u32 row, ai::Brain& b, const ai::BrainDef& d, u32 from);
    static void hoglin_attacks(ai::Brain& b, const ai::BrainDef& d, u64 whom);
    static void tell_hoglins_to_attack(Game& g, ai::Brain& b, const ai::BrainDef& d, u32 whom);
    static void tell_hoglins_to_retreat(Game& g, ai::Brain& b, const ai::BrainDef& d, u32 from);
    // ---- behaviors_core.cpp
    static bool look_at_entity_trigger(T& t, const Row& row, void* state);
    // ---- mob_sniffer.cpp: what a sniffer asks of itself, and the inner classes of SnifferAi
    static void sniffer_to(T& t, u8 state);
    static void sniffer_reset(T& t);
    static bool sniffer_can_sniff(T& t);
    static bool sniffer_can_dig(T& t);
    static bool sniffer_can_dig(T& t, proto::BlockPos pos);
    static bool sniffer_dig_position(T& t, proto::BlockPos& out);
    static bool sniffer_goes_on(T& t, const Row& row, void* state);
    static void sniffer_panic_start(T& t, const Row& row, void* state);
    static void sniffer_love_start(T& t, const Row& row, void* state);
    static void sniffer_tempt_start(T& t, const Row& row, void* state);
    static bool digging_can_start(T& t, const Row& row, void* state);
    static void digging_start(T& t, const Row& row, void* state);
    static bool digging_can_still_use(T& t, const Row& row, void* state);
    static void digging_stop(T& t, const Row& row, void* state);
    static void rising_start(T& t, const Row& row, void* state);
    static bool rising_can_still_use(T& t, const Row& row, void* state);
    static void rising_stop(T& t, const Row& row, void* state);
    static void happy_start(T& t, const Row& row, void* state);
    static void happy_stop(T& t, const Row& row, void* state);
    static bool scenting_can_start(T& t, const Row& row, void* state);
    static void scenting_start(T& t, const Row& row, void* state);
    static void scenting_stop(T& t, const Row& row, void* state);
    static bool searching_can_start(T& t, const Row& row, void* state);
    static void searching_start(T& t, const Row& row, void* state);
    static bool searching_can_still_use(T& t, const Row& row, void* state);
    static void searching_stop(T& t, const Row& row, void* state);
    static bool sniffing_can_start(T& t, const Row& row, void* state);
    static void sniffing_start(T& t, const Row& row, void* state);
    static bool sniffing_can_still_use(T& t, const Row& row, void* state);
    static void sniffing_stop(T& t, const Row& row, void* state);
    // ---- behaviors_jump.cpp: a jump of several blocks (and what a class of it shares: behaviors_jump.hpp)
    static void set_pose(T& t, u8 pose);
    static bool mid_jump_can_still_use(T& t, const Row& row, void* state);
    static void mid_jump_start(T& t, const Row& row, void* state);
    static void mid_jump_stop(T& t, const Row& row, void* state);
    static bool long_jump_can_start(T& t, const Row& row, void* state);
    static void long_jump_start(T& t, const Row& row, void* state);
    static bool long_jump_can_still_use(T& t, const Row& row, void* state);
    static void long_jump_tick(T& t, const Row& row, void* state);
    static bool long_jump_take_off(T& t, LongJumpState& s);
    static bool long_jump_lands(T& t, proto::BlockPos pos);
    static bool long_jump_vector(T& t, const Row& row, proto::BlockPos pos, double out[3]);
    template <class Next, class Lands>
    static void long_jump_pick(T& t, const Row& row, LongJumpState& s, ai::JumpCandidates& left, Next&& next, Lands&& lands);
    // ---- mob_goat.cpp: RamTarget and PrepareRamNearestTarget
    static bool ram_would_hit(T& t, u32 target);
    static void ram_finish(T& t);
    static void ram_hit(T& t, const Row& row, const RamState& s, u32 target);
    static bool ram_at_horn_breaker(const T& t);
    static bool ram_can_still_use(T& t, const Row& row, void* state);
    static void ram_start(T& t, const Row& row, void* state);
    static void ram_tick(T& t, const Row& row, void* state);
    static bool ram_start_position(T& t, const Row& row, proto::BlockPos target, proto::BlockPos& out);
    static void ram_choose(T& t, const Row& row, PrepareRamState& s, u32 target);
    static void prepare_ram_start(T& t, const Row& row, void* state);
    static bool prepare_ram_can_still_use(T& t, const Row& row, void* state);
    static void prepare_ram_tick(T& t, const Row& row, void* state);
    static void prepare_ram_stop(T& t, const Row& row, void* state);
    // ---- behaviors_water.cpp: what lives where land meets water
    static bool trigger_if(T& t, const Row& row, void* state);
    static bool random_swim_trigger(T& t, const Row& row, void* state);
    static bool find_land_trigger(T& t, const Row& row, void* state);
    static bool find_land_near_liquid_trigger(T& t, const Row& row, void* state);
    static bool lay_spawn_trigger(T& t, const Row& row, void* state);
    static bool find_liquid_trigger(T& t, const Row& row, void* state);
    static void sense_in_water(T& t);
    // ---- mob_creaking.cpp
    static bool can_move(const T& t);  // "Creaking::canMove"
    static bool creaking_swim_can_start(T& t, const Row& row, void* state);
    // ---- mob_frog.cpp: a frog's own
    static void sense_frog_attackables(T& t);
    static bool croak_can_start(T& t, const Row& row, void* state);
    static void croak_start(T& t, const Row& row, void* state);
    static bool croak_can_still_use(T& t, const Row& row, void* state);
    static void croak_tick(T& t, const Row& row, void* state);
    static void croak_stop(T& t, const Row& row, void* state);
    static bool tongue_can_start(T& t, const Row& row, void* state);
    static void tongue_start(T& t, const Row& row, void* state);
    static bool tongue_can_still_use(T& t, const Row& row, void* state);
    static void tongue_eat(T& t, u32 target);
    static void tongue_tick(T& t, const Row& row, void* state);
    static void tongue_stop(T& t, const Row& row, void* state);
    static void preferred_jump_start(T& t, const Row& row, void* state);
    static void preferred_jump_tick(T& t, const Row& row, void* state);
    static bool frog_lands(T& t, proto::BlockPos pos);
    // ---- behaviors_shared.cpp: what more than one of the brains has - what they are for is said there...
    static u32 named(Game& g, ai::Named& who);
    static u32 living_named(T& t, u32 memory);
    static void walk_and_look_at(T& t, const ai::Tracker& tracker, float speed, i32 close_enough);
    static bool near_center(proto::BlockPos pos, const T& t, double distance);
    static bool near_center(const i32 (&pos)[3], double x, double y, double z, double distance);
    static bool can_breed(const Game& g, u32 row);
    static bool wants_to_pick_up(T& t, u32 item);
    static bool can_pick_up_loot(const T& t);
    static constexpr double kThrow[3] = {0.30000001192092896, 0.30000001192092896, 0.30000001192092896};
    static void throw_item(Game& g, u32 slot, item::ItemStack stack, const double (&at)[3], const double (&speed)[3] = kThrow,
                           float below_eyes = 0.3f);
    static void sense_items(T& t);
    // ...and the behaviours
    static bool interactable_door(const Game& g, proto::BlockPos pos, bool& open);
    static bool comes_through(T& t, proto::BlockPos door);
    static void close_doors(T& t, const proto::BlockPos* from, const proto::BlockPos* to);
    static bool door_trigger(T& t, const Row& row, void* state);
    static bool wanted_item_trigger(T& t, const Row& row, void* state);
    static bool interact_with_trigger(T& t, const Row& row, void* state);
    static bool look_and_interact_trigger(T& t, const Row& row, void* state);
    static bool target_location_trigger(T& t, const Row& row, void* state);
    static bool stop_being_angry_trigger(T& t, const Row& row, void* state);
    static bool stroll_to_poi_trigger(T& t, const Row& row, void* state);
    static bool stroll_around_poi_trigger(T& t, const Row& row, void* state);
    static bool stroll_to_poi_list_trigger(T& t, const Row& row, void* state);
    static bool schedule_trigger(T& t, const Row& row, void* state);
};

// NearestVisibleLivingEntities.findClosest(filter): the nearest of them the filter takes and that is seen. kNone: none.
template <class Pred>
u32 Behaviors::visible_closest(T& t, Pred&& pred) {
    ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestVisibleLivingEntities);
    if (!m) return entity::kNone;
    ai::EntityList& list = m->v.list;
    for (u32 i = 0; i < list.count; ++i) {
        const u32 row = t.g.ents_.resolve(list.items[i]);
        if (row == entity::kNone) continue;  // (gone since the sensor looked: it is nobody's nearest)
        if (pred(row) && visible_at(t, list, i, row)) return row;
    }
    return entity::kNone;
}

}  // namespace server
