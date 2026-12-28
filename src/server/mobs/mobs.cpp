// SPDX-License-Identifier: GPL-3.0-or-later
// A mob's mind, the game's side of it (docs/conventions/mob-ai.md): a mind made and ended with its entity,
// its thought in vanilla's place in the entity's tick, who is near, what a place is worth, whom it may take
// for a target, when it is gone for being far from everybody, what it says, and what an operator is told.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   LivingEntity.aiStep (applyInput, isImmobile), Mob.serverAiStep, Mob.baseTick (the ambient sound),
//   Mob.checkDespawn, EntityGetter.getNearestPlayer / getNearestEntity, TargetingConditions.test,
//   LivingEntity.hasLineOfSight / getVisibilityPercent, Animal.getWalkTargetValue,
//   ServerLevel.sendBlockUpdated (the paths near a block that changed),
//   LevelDebugSynchronizers, TrackingDebugSynchronizer, ServerDebugSubscribers (what an operator is told)
// The engine itself - the selector, the controls, the navigation, the search - is src/ai, pure and tested
// with no game; the goals are server/mobs/goals_*.cpp. Whose turn it is, is server/entities/physics.cpp's (tick_living).
//
//   Mob.setTarget / getTarget (asValidTarget), Mob.canAttack and LivingEntity's, LivingEntity.setLastHurtByMob /
//   getLastHurtByMob (resolveMobResponsibleForDamage), Sensing.hasLineOfSight, Mob.isWithinMeleeAttackRange,
//   Mob.doHurtTarget, Mob.getMaxFallDistance, DifficultyInstance (a fight: the last part of this file)
//
// What is NOT here:
//   * Sensing as a set: whether a target is seen is kept for the tick of the one last asked about;
//   * what a mob picks up (server/mobs/pickup.cpp), what it uses in a hand (server/mobs/item_use.cpp);
//   * minds packed in the order of creation: a mind takes the place of one of its type that is gone.
//
// A mob whose tag says NoAI has a mind like any other - its goals are told to an operator, it is heard, it
// may be gone for being far away - and is never asked what it wants (Mob.isEffectiveAi), nor moved.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "server/entities/enchantment_effects.hpp"
#include "server/mobs/behaviors.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"
#include "server/mobs/jockeys.hpp"

#include "ai/control.hpp"
#include "base/aligned.hpp"
#include "entity/riding.hpp"
#include "world/block.hpp"

#include "item/combat.hpp"
#include "phys/mth.hpp"
#include "server/entities/combat.hpp"

#include PROTO_GEN_BLOCK_DATA_HPP
#include PROTO_GEN_COMBAT_HPP
#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace gp = proto::gen::physics;
namespace dmg = proto::gen::damage;

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

// What the rows are to a selector, and where a mind keeps the state of each: made once from the generated
// rows and the size of each kind's state (kGoalOps).
struct Layout {
    static constexpr usize kRows = std::size(mobs::kRows);
    static constexpr usize kTypes = std::size(mobs::kMobs);
    ai::SelectorRow rows[kRows];
    u16 offset[kRows];  // of the row's state behind its mind
    u16 size[kTypes];   // of a mind of the type, with its rows' states
    Layout() {
        for (usize i = 0; i < kRows; ++i) {
            const mobs::GoalRow& r = mobs::kRows[i];
            rows[i] = {r.priority, r.flags, (r.bits & mobs::kRowEveryTick) != 0, (r.bits & mobs::kRowKept) == 0,
                       (r.bits & mobs::kRowLeftOut) != 0};
        }
        for (usize t = 0; t < kTypes; ++t) {
            const mobs::Mob& m = mobs::kMobs[t];
            usize at = own_end(static_cast<u32>(t));                   // (behind what its classes keep of their own: goals.hpp)
            if (m.brain != mobs::kNoBrain) at += brain_room(m.brain);  // (...and its Brain: behaviors.hpp)
            const auto lay = [&](u32 first, u32 count) {
                for (u32 i = first; i < first + count; ++i) {
                    offset[i] = static_cast<u16>(at);
                    at += (kGoalOps[mobs::kRows[i].kind].state_size + 7u) & ~7u;
                }
            };
            lay(m.goals, m.goal_count);
            lay(m.targets, m.target_count);
            size[t] = static_cast<u16>((sizeof(ai::Mind) + at + 63u) & ~63u);  // (a mind begins on a cache line)
        }
    }
};
const Layout& layout() {
    static const Layout made;
    return made;
}

// Whose goals a selector's rows are: the functions of each row's kind, over its state.
struct Host {
    Game::MobTick& t;
    u32 first;       // of the selector's rows in gen::mobs::kRows
    u32 absent = 0;  // the rows that are not there now (Mind::absent, absent_targets)
    ALWAYS_INLINE const mobs::GoalRow& row(u32 r) const { return mobs::kRows[first + r]; }
    ALWAYS_INLINE void* state(u32 r) const { return t.mind.state() + layout().offset[first + r]; }
    bool can_use(u32 r) {
        if (UNLIKELY(absent >> r & 1)) return false;  // (a goal that was taken away is not asked)
        return kGoalOps[row(r).kind].can_use(t, row(r), state(r));
    }
    bool can_continue(u32 r) {
        const GoalOps& ops = kGoalOps[row(r).kind];
        return (ops.can_continue ? ops.can_continue : ops.can_use)(t, row(r), state(r));
    }
    void start(u32 r) {
        if (const auto fn = kGoalOps[row(r).kind].start) fn(t, row(r), state(r));
    }
    void stop(u32 r) {
        if (const auto fn = kGoalOps[row(r).kind].stop) fn(t, row(r), state(r));
    }
    void tick(u32 r) {
        if (const auto fn = kGoalOps[row(r).kind].tick) fn(t, row(r), state(r));
    }
};

constexpr usize kMindBlock = 64 * 1024;

}  // namespace

void* goal_state(ai::Mind& m, u32 kind) {
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m.type]];
    for (u32 i = type.goals; i < type.goals + u32{type.goal_count}; ++i)
        if (mobs::kRows[i].kind == kind) return m.state() + layout().offset[i];
    return nullptr;
}

void end_own(ai::Mind& mind) {
    // By a class's number: what ends what it keeps; null, where that is plain data or nothing.
    static constexpr auto kEnds = []<usize... kNumbers>(std::index_sequence<kNumbers...>) {
        constexpr auto end = []<class T>(std::type_identity<T>) -> void (*)(void*) {
            if constexpr (!std::is_void_v<T>)
                if constexpr (!std::is_trivially_destructible_v<T>) return [](void* at) { std::destroy_at(static_cast<T*>(at)); };
            return nullptr;
        };
        return std::array<void (*)(void*), sizeof...(kNumbers)>{end(std::type_identity<typename OwnOf<kNumbers>::type>{})...};
    }(std::make_index_sequence<mobs::kClassCount>{});
    const u32 mob = mobs::kMobOf[mind.type];
    for (const unsigned char cls : mobs::kChain[mob]) {
        if (cls == mobs::kNoClass) break;
        if (UNLIKELY(kEnds[cls] != nullptr)) kEnds[cls](mind.state() + kOwnAt[mob][cls]);
    }
}

// ---------------------------------------------------------------------------- a mind is made, and ended

// Mob's constructor, for a type that thinks: the two selectors with nothing running, the controls with
// nothing wanted, a navigation that may look at sixteen nodes a block of the follow range the type is made
// with - and what making each goal does to it (registerGoals).
void Game::make_mind(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    const u8 mi = mobs::kMobOf[ents_.type[row]];
    DCHECK(mi != mobs::kNoMob);
    if (slot >= mind_of_slot_.size()) mind_of_slot_.resize(std::max<usize>(ents_.slot_count(), slot + 1), nullptr);
    if (mind_of_slot_[slot]) return;
    const usize size = layout().size[mi];
    if (mind_free_.size() <= mi) mind_free_.resize(Layout::kTypes);
    void* at;
    if (!mind_free_[mi].empty()) {
        at = mind_free_[mi].back();
        mind_free_[mi].pop_back();
    } else {
        // Blocks that never move: a goal may make a mob in the middle of a pass, and with it a mind.
        if (mind_blocks_.empty() || mind_block_used_ + size > kMindBlock) {
            mind_blocks_.push_back(static_cast<u8*>(base::aligned_new(64, kMindBlock)));
            if (!mind_blocks_.back()) std::abort();
            mind_block_used_ = 0;
        }
        at = mind_blocks_.back() + mind_block_used_;
        mind_block_used_ += size;
    }
    ai::Mind* m = new (at) ai::Mind{};
    std::memset(m->state(), 0, size - sizeof(ai::Mind));
    m->type = ents_.type[row];
    m->size = static_cast<u16>(size);
    m->slot = slot;
    m->body_yaw = ents_.yaw[row];  // (Entity.load: "setYBodyRot(getYRot())" - apply_entity_tag says it again)
    ai::nav_init(m->nav, ents_.attrs.base(slot, attr::kFollowRange));
    const mobs::Mob& type = mobs::kMobs[mi];
    m->nav.kind = type.nav;  // Mob.createNavigation
    if (UNLIKELY(type.nav_length != 0.0f))
        ai::nav_set_required_length(m->nav, type.nav_length, static_cast<float>(ents_.attrs.value(slot, attr::kFollowRange)));
    if (UNLIKELY(type.nav_floats)) m->nav.can_float = m->steer.floats = true;  // (as making a FloatGoal does)
    register_goals(*m);
    m->absent_targets = ((1u << type.late_targets) - 1u) << (type.target_count - type.late_targets);
    for (u32 i = type.targets; i < type.targets + u32{type.target_count}; ++i)
        if (const auto fn = kGoalOps[mobs::kRows[i].kind].made) fn(*m, mobs::kRows[i]);
    m->index = static_cast<u32>(minds_.size());
    minds_.push_back(m);
    mind_of_slot_[slot] = m;
    make_brain(*m);  // (LivingEntity's constructor: "brain = makeBrain(Brain.Packed.EMPTY)" - before its classes')
    mob_made(*m);    // (what its classes' constructors do: server/mobs/mob_animals.cpp)
    if (const auto fn = hooks_of(m->type).ear) *fn(*m) = {};  // (nothing is heard, which is not nought: Vibration::kNone)
    if (const auto fn = hooks_of(m->type).made) fn(*this, *m);
    wake(slot);
}

// Mob.removeAllGoals, of all of them: each that runs is stopped, and none is asked any more - until register_goals has them
// there again. (Of a class that has its goals for a part of its life: AgeableMob.ageBoundaryReached. A stop may ask the game for
// something, and so has a tick of the mob in hand.)
void Game::remove_goals(MobTick& t) {
    ai::Mind& m = t.mind;
    Host host{t, t.type.goals};
    for (u32 left = m.running[0]; left; left &= left - 1)
        ai::selector_stop(m.running[0], static_cast<u32>(std::countr_zero(left)), host);
    m.absent = (1u << t.type.goal_count) - 1u;
    static_assert([] {  // (a bit a row, and one more to count from)
        for (const mobs::Mob& mob : mobs::kMobs)
            if (mob.goal_count >= 32) return false;
        return true;
    }());
}

// Mob.registerGoals, but for whom it is after: of a new mind, and of one whose goals were removed - they are new ones, with
// nothing in their fields. (Those its classes add and take away are not there until one of them says so: mob_made.)
void Game::register_goals(ai::Mind& m) {
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m.type]];
    const Layout& lay = layout();
    for (u32 i = type.goals; i < type.goals + u32{type.goal_count}; ++i) {
        const GoalOps& ops = kGoalOps[mobs::kRows[i].kind];
        std::memset(m.state() + lay.offset[i], 0, ops.state_size);
        if (ops.made) ops.made(m, mobs::kRows[i]);
    }
    m.absent = ((1u << type.late) - 1u) << (type.goal_count - type.late);
}

void Game::end_mind(u32 slot) {
    ai::Mind* m = mind_of(slot);
    if (!m) return;
    if (m->walker != ~0u) {
        walkers_[m->walker] = walkers_.back();
        mind_of_slot_[walkers_[m->walker]]->walker = m->walker;
        walkers_.pop_back();
    }
    ai::nav_stop(m->nav, path_pool_);
    forget_stabbed(*m);
    end_brain(*m);
    end_own(*m);
    minds_[m->index] = minds_.back();
    minds_[m->index]->index = m->index;
    minds_.pop_back();
    mind_of_slot_[slot] = nullptr;
    if (slot < mind_debug_.size()) mind_debug_[slot] = {};
    mind_free_[mobs::kMobOf[m->type]].push_back(m);
    wake(slot);
}

// ---------------------------------------------------------------------------- what a mind reads of its mob

// Mob.getMaxFallDistance: getComfortableFallDistance(0) - "Mth.floor(0 + 3.0f)" - of one that has no target;
// after one it takes a fall that leaves it a third of its health, less by the difficulty - a creeper, one
// that leaves it a point.
i32 Game::max_fall_of(u32 slot, u32 row) const {
    const ai::Mind* m = mind_of(slot);
    if (LIKELY(!m || !(m->target != 0 || (m->bits & ai::kHasBrain)) || target_of(row, *m) == kNone)) return 3;
    const float health_now = health(row);
    if (mobs::kMobs[mobs::kMobOf[ents_.type[row]]].fall == mobs::kFallCreeper)
        return floor_int(static_cast<double>(health_now - 1.0f + 3.0f));
    i32 sacrifice = java_int(static_cast<double>(health_now - max_health(row) * 0.33f));  // (a tag's Health may be no number)
    sacrifice -= (3 - static_cast<i32>(difficulty_)) * 4;
    if (sacrifice < 0) sacrifice = 0;
    return floor_int(static_cast<double>(static_cast<float>(sacrifice) + 3.0f));
}

namespace {
// What a sniffer's search for a path is by while it is in water or burns: water costs it nothing.
constexpr auto kSnifferWadesMalus = [] {
    std::array<float, gen::path::kTypeCount> malus{};
    std::copy_n(mobs::kMalus[mobs::kMalusRow[entity_type::kSniffer]], malus.size(), malus.begin());
    malus[gen::path::kWater] = 0.0f;
    return malus;
}();
}  // namespace

ai::Self Game::self_of(u32 slot, u32 row, const phys::Kind& kind) const {
    const Mover& mv = movers_[slot];
    const u32 type = ents_.type[row];
    const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[type]];
    ai::Self s{};
    s.x = ents_.x[row], s.y = ents_.y[row], s.z = ents_.z[row];
    s.yaw = ents_.yaw[row], s.pitch = ents_.pitch[row], s.head_yaw = ents_.head_yaw[row];
    s.width = kind.width, s.height = kind.height, s.eye_height = kind.eye_height;
    s.max_up_step = kind.max_up_step;
    s.follow_range = static_cast<float>(ents_.attrs.value(slot, attr::kFollowRange));
    s.movement_speed = ents_.attrs.value(slot, attr::kMovementSpeed);
    s.on_ground = mv.body.on_ground;
    s.in_water = mv.body.in_water, s.eyes_in_water = mv.body.eyes_in_water;
    s.in_lava = !mv.body.first_tick && mv.body.lava_height > 0;  // Entity.isInLava
    s.malus = mobs::kMalus[mobs::kMalusRow[type]];
    if (UNLIKELY(mob.classes & mobs::kClassTamableAnimal)) s.malus = malus_of(row, mind_of(slot));
    if (UNLIKELY(heart_bound(row))) {  // Creaking.setTransient, and what its navigation's search asks (HomeNodeEvaluator)
        s.malus = mobs::kHeartBoundMalus;
        s.has_home = true;
        std::copy_n(ents_.cold(row)->home_pos, 3, s.home);
    }
    if (UNLIKELY(!ents_.homes.none()))
        if (const entity::Home* home = ents_.homes.find(slot)) {
            s.home_radius = home->radius;
            std::copy_n(home->at, 3, s.home_position);
        }
    // CollisionContext.of(mob), of what a block asks of it (phys: who_of).
    s.who.somebody = true;
    s.who.bottom = s.y;
    s.who.snow = mv.body.fall_distance > 2.5                          ? world::Who::kSnowFalling
                 : phys::walks_on_snow(kind) || mv.body.leather_boots ? world::Who::kSnowAbove
                                                                      : world::Who::kSnowNone;
    s.who.lava = kind.lava_walker;
    s.max_head_x = mob.max_head_x, s.max_head_y = mob.max_head_y, s.head_rot_speed = mob.head_rot_speed;
    // Armadillo.getMaxHeadYRot: "isScared() ? 0 : 32"
    if (UNLIKELY(mob.classes & mobs::kClassArmadillo) && ents_.state(row) != 0) s.max_head_y = 0;
    // Sniffer.onPathfindingStart: "if (isOnFire() || isInWater()) setPathfindingMalus(PathType.WATER, 0.0f)" - and
    // onPathfindingDone: -1, what its constructor set.
    if (UNLIKELY(mob.classes & mobs::kClassSniffer) &&
        (s.in_water || (mv.body.fire_ticks > 0 && !mv.body.fire_immune)))  // Entity.isOnFire
        s.search_malus = kSnifferWadesMalus.data();
    if (UNLIKELY(ents_.mounted(row))) {
        s.rides = is_passenger(row);
        // Mob.getPathfindingMalus: "if (getControlledVehicle() instanceof Mob riding && riding.shouldPassengersInheritMalus())
        // inheritFrom = riding" - Strider's: "return true".
        if (const u32 on = controlled_vehicle(row); on != kNone && ents_.type[on] == entity_type::kStrider)
            s.malus = mobs::kMalus[mobs::kMalusRow[entity_type::kStrider]];
    }
    if (const auto fn = hooks_of(type).self; UNLIKELY(fn != nullptr))
        if (const ai::Mind* m = mind_of(slot)) fn(*this, row, *m, s);
    return s;
}

ai::NavEnv Game::nav_env() {
    return {world_,
            path_scratch_,
            path_pool_,
            static_cast<i64>(time_),
            (debug_enabled_ >> gen::debug_subscription::kEntityPaths & 1) != 0,
            [](void* game, BlockPos pos) { return static_cast<const Game*>(game)->sees_sky(pos); },
            this,
            sea_level_,
            [](void* game, u32 slot) {
                const Game& g = *static_cast<const Game*>(game);
                return g.max_fall_of(slot, g.ents_.by_slot(slot));
            },
            {this, [](void* game, u32 bound) { return static_cast<Game*>(game)->random_int(bound); }}};
}

// phys::resize goes by Entity.getFluidJumpThreshold, as its class has it: Entity's own or - a Breeze's - as high as its eyes. No
// type that thinks has a row that says another (a SulfurCube's class says its own behind it: ClassHooks::body).
static_assert([] {
    for (u32 type = 0; type < entity_type::kCount; ++type)
        if (mobs::kMobOf[type] != mobs::kNoMob &&
            gp::kEntity[type].jump_threshold !=
                phys::fluid_jump_threshold(entity_type::kInfo[type].eye_height, gp::kEntity[type].shallow_to_eyes))
            return false;
    return true;
}());

// The body a living entity is now, to the physics and to its mind: its type's - a Kind that was made once - or,
// of one whose attributes are its own or that is of another size than its type's, its own.
phys::Kind Game::kind_of(u32 slot, u32 row) const {
    phys::Kind kind =
        movers_[slot].own_physics ? phys::living_kind(ents_.type[row], physics_values(slot)) : phys::living_kind(ents_.type[row]);
    if (const entity::Cold* cold = ents_.cold(row); UNLIKELY(cold != nullptr) && has_own_size(row, *cold)) resize_body(row, kind);
    return kind;
}

// ...of one that is of another size than its type's, that size (Entity.refreshDimensions) - and what else its class makes of its
// body by what it is now.
void Game::resize_body(u32 row, phys::Kind& kind) const {
    const PoseSize size = size_of(row);
    phys::resize(kind, size.width, size.height, size.eyes);
    if (const auto fn = hooks_of(ents_.type[row]).body; UNLIKELY(fn != nullptr)) fn(*this, row, kind);
}

// One mob's tick, to its mind: who it is and what it reads of its body now.
Game::MobTick Game::tick_of(u32 slot, u32 row, ai::Mind& mind, const phys::Kind& kind) {
    MobTick t{*this, slot, row, mind, mobs::kMobs[mobs::kMobOf[ents_.type[row]]], self_of(slot, row, kind), nav_env()};
    if (UNLIKELY(mind.bits & ai::kHasBrain)) {
        t.brain = brain_of(mind);
        t.def = &brain_def(t.brain->def);
    }
    return t;
}

// What a mind turned, onto the entity: its yRot, its pitch, its head.
void Game::store_self(u32 row, const ai::Self& self) {
    ents_.yaw[row] = self.yaw, ents_.pitch[row] = self.pitch, ents_.head_yaw[row] = self.head_yaw;
}

// ---------------------------------------------------------------------------- the thought

// LivingEntity.aiStep from applyInput to the controls: Mob.serverAiStep. Its place in the entity's tick, and
// what moves the body by what it leaves in the mind's Steer, is tick_living's.
void Game::think(MobTick& t) {
    ai::Mind& m = t.mind;
    const ClassHooks& own_code = hooks_of(m.type);
    const bool creaking = UNLIKELY(t.type.classes & mobs::kClassCreaking);
    // Mob.isLookControlActive: not in the tick behind a command that turned it (Mob.tick forgets it at its end - of one that dies
    // or has no thought as well).
    const bool look_held = UNLIKELY(m.bits & ai::kLookHeld);
    if (look_held) m.bits &= static_cast<u8>(~ai::kLookHeld);
    if (creaking) creaking_looks(t);             // (the head of Creaking.aiStep, which comes before Monster's: mob_creaking.cpp)
    m.steer.xxa *= 0.98f, m.steer.zza *= 0.98f;  // applyInput
    // isImmobile: what dies wants nothing. A horse has its own answer to it (AbstractHorse.isImmobile: "super.isImmobile()
    // && isVehicle() && isSaddled() || isEating() || isStanding()"): one that grazes wants nothing - and one that dies with
    // nobody on it goes on wanting what it did, for its twenty ticks.
    if (UNLIKELY(t.type.classes & mobs::kClassAbstractHorse ? horse_immobile(t.row)
                 : own_code.immobile                        ? own_code.immobile(*this, t.row)
                                                            : dead_or_dying(t.row))) {
        m.steer.jumping = false;
        m.steer.xxa = 0.0f, m.steer.zza = 0.0f;
        return;
    }
    // Mob.isEffectiveAi: one whose tag says NoAI has its goals, and is not asked (nor moved: tick_living). (What a
    // polar bear's tick does behind its thought is done all the same: PolarBear.tick.)
    if (UNLIKELY(no_ai(t.row))) {
        if (UNLIKELY(t.type.classes & mobs::kClassPolarBear)) polar_bear_step(t);
        return;
    }
    ++m.no_action_time;
    // The two selectors, targets first: on the mob's even ticks - by its id - and on its first they look
    // (GoalSelector.tick), on the others only the goals that ask for every tick are ticked.
    const u64 tick_count = tick_count_in_turn(t.slot);
    const bool looks = ((tick_count + static_cast<u64>(t.slot + 1)) & 1) == 0 || tick_count <= 1;
    const Layout& lay = layout();
    for (const u32 sel : {1u, 0u}) {
        const u32 first = sel ? t.type.targets : t.type.goals, count = sel ? t.type.target_count : t.type.goal_count;
        if (count == 0) continue;
        Host host{t, first, sel ? m.absent_targets : m.absent};
        const std::span<const ai::SelectorRow> rows{lay.rows + first, count};
        if (looks)
            ai::selector_tick(m.running[sel], m.locked[sel], sel ? u8{0} : m.disabled, rows, host);
        else if (m.running[sel])
            ai::selector_tick_running(m.running[sel], rows, false, host);
    }
    // (A goal may have hit something, and what a hit makes or removes moves rows: its own, by its slot again.)
    if (UNLIKELY((t.row = ents_.by_slot(t.slot)) == kNone)) return;
    // (A creaking that may not move: its navigation does not tick, nor do its controls - CreakingPathNavigation,
    // CreakingMoveControl, CreakingLookControl; its CreakingJumpControl says "setJumping(false)", and keeps the wish.)
    const bool frozen = creaking && creaking_frozen(t.row);
    if (LIKELY(!frozen)) ai::nav_tick(m, t.self, t.env, &t.way());  // (its own navigation, which moves what it steers)
    // customServerAiStep: of a class that thinks with a Brain, the brain's tick and what its class does behind it
    // (server/mobs/brains.cpp). (An Animal's is "if (getAge() != 0) inLove = 0" - asked where its love is: Game::in_love.)
    if (UNLIKELY(t.brain != nullptr) && LIKELY(!own_code.brain_ticks || own_code.brain_ticks(*this, t.row))) {
        brain_tick(t);
        if (UNLIKELY(t.row == kNone)) return;
    }
    // ...and of an enderman, the day that sends it off (server/mobs/mob_enderman.cpp); of a blaze, the height it keeps above
    // whom it is after (server/mobs/mob_blaze.cpp); of a zombified piglin, its anger and its kind called to it
    // (server/mobs/mob_zombified_piglin.cpp).
    if (UNLIKELY(t.type.classes & mobs::kClassEnderman)) enderman_step(t);
    if (UNLIKELY(t.type.classes & mobs::kClassBlaze)) blaze_step(t);
    if (UNLIKELY(t.type.classes & mobs::kClassZombifiedPiglin)) zombified_piglin_step(t);
    if (UNLIKELY(t.type.classes & mobs::kClassVindicator)) vindicator_step(t);  // (mob_vindicator.cpp)
    if (UNLIKELY(own_code.step != nullptr)) {                                   // (class_hooks.hpp)
        own_code.step(t);
        if (UNLIKELY(t.row == kNone)) return;
    }
    if (UNLIKELY(t.type.classes & mobs::kClassCamel)) camel_gets_up_to_go(t);  // Camel.CamelMoveControl
    if (UNLIKELY(own_code.move_control != nullptr)) {
        own_code.move_control(t);
        if (UNLIKELY(t.row == kNone)) return;
    } else if (UNLIKELY(t.type.move_control == mobs::kControlSmooth)) {
        // SmoothSwimmingMoveControl.tick: "if (applyGravity && mob.isInWater())
        // mob.setDeltaMovement(mob.getDeltaMovement().add(0.0, 0.005, 0.0))", whatever it wants.
        if (t.type.smooth.gravity && t.self.in_water) {
            ents_.vx[t.row] = ents_.vx[t.row] + 0.0;
            ents_.vy[t.row] = ents_.vy[t.row] + gp::kEntity[m.type].control_in_water;
            ents_.vz[t.row] = ents_.vz[t.row] + 0.0;
        }
        ai::smooth_swim_control(m, t.self, t.type.smooth);
    } else if (UNLIKELY(t.type.move_control == mobs::kControlFish)) {
        double vel[3] = {ents_.vx[t.row], ents_.vy[t.row], ents_.vz[t.row]};
        ai::fish_move_control(m, t.self, vel);
        ents_.vx[t.row] = vel[0], ents_.vy[t.row] = vel[1], ents_.vz[t.row] = vel[2];
    } else if (UNLIKELY(t.type.fly.max_turn != 0)) {
        fly(t, t.type.fly);
    } else if (LIKELY(!frozen)) {
        ai::move_control(m, t.self, world_);
    }
    if (UNLIKELY(frozen || look_held))
        ;
    else if (UNLIKELY(own_code.look_control != nullptr))
        own_code.look_control(t);
    else if (UNLIKELY(t.type.smooth_look != 0))
        ai::smooth_look_control(m, t.self, t.type.smooth_look, &t.way().nav);  // SmoothSwimmingLookControl
    else if (UNLIKELY(t.type.classes & mobs::kClassShulker))
        shulker_look(t);  // Shulker.ShulkerLookControl
    else if (LIKELY(!(t.type.classes & mobs::kClassCamel) || !ents_.mounted(t.row) || controlling_passenger(t.row) == kNone))
        // (Camel.CamelLookControl.tick: "if (!hasControllingPassenger()) super.tick()": a mob steers it - a player's has no
        // thought.) (Frog.FrogLookControl.resetXRotOnTick: "getTongueTarget().isEmpty()")
        ai::look_control(m, t.self,
                         UNLIKELY(t.type.classes & mobs::kClassFrog) && ents_.tongue_target(t.row) != 0 &&
                             ents_.by_net_id(ents_.tongue_target(t.row)) != kNone,
                         &t.way().nav);
    if (UNLIKELY(frozen))
        m.steer.jumping = false;
    else if (UNLIKELY(own_code.jump_control != nullptr))
        own_code.jump_control(t);
    else
        ai::jump_control(m);
    // ...and what a polar bear's tick does behind the rest of it: its warning's count, its anger (mob_polar_bear.cpp).
    if (UNLIKELY(t.type.classes & mobs::kClassPolarBear)) polar_bear_step(t);
    list_walker(m);
    if (ai::Mind& way = t.way(); UNLIKELY(&way != &m)) list_walker(way);  // (whom it steers, which had its own thought before it)
}

// Who follows a path is listed: a block that changes asks them (paths_near). (By what the list says: a path may be gone since the
// last thought - a goal that was taken away stops its navigation.)
void Game::list_walker(ai::Mind& m) {
    const bool has_path = !m.nav.done();
    if (LIKELY(has_path == (m.walker != ~0u))) return;
    if (has_path) {
        m.walker = static_cast<u32>(walkers_.size());
        walkers_.push_back(m.slot);
    } else {
        walkers_[m.walker] = walkers_.back();
        mind_of_slot_[walkers_[m.walker]]->walker = m.walker;
        walkers_.pop_back();
        m.walker = ~0u;
    }
}

// ---------------------------------------------------------------------------- a mob that steers, and one that carries

// Mob.getNavigation, getMoveControl: "if (getControlledVehicle() instanceof Mob riding) return riding.getNavigation()", which
// asks the same of what that steers: who walks for a mob is the lowest of those that steer each other.
u32 Game::walks_for(u32 row) const {
    for (u32 on; (on = controlled_vehicle(row)) != kNone && mind_of(ents_.slot[on]);) row = on;
    return row;
}

ai::Mind& Game::way_of(const MobTick& t) {
    const u32 on = walks_for(t.row);
    return on == t.row ? t.mind : *mind_of(ents_.slot[on]);
}

// ...and whose navigation that is ("PathNavigation.mob"): who stands where, and how it walks.
const ai::Self& Game::goer_of(const MobTick& t) {
    const u32 on = walks_for(t.row);
    if (on == t.row) return t.self;
    const u32 slot = ents_.slot[on];
    return goer_ = self_of(slot, on, kind_of(slot, on));
}

bool Game::carries_mob(u32 row) const {
    const u32 first = first_passenger(row);
    return first != kNone && entity_type::kInfo[ents_.type[first]].mob;
}

// Mob.updateControlFlags, which Mob.tick ends in on every fifth of its ticks: what a mob steers neither goes, jumps nor looks of
// its own accord - its goals that would do any of these stop, and are not asked -, and what sits in a boat does not jump. (A
// class that says it otherwise - a ravager - has it in its hooks: `controls`.)
void Game::update_control_flags(u32 row, ai::Mind& m) {
    if (tick_count_in_turn(m.slot) % 5 != 0) return;
    const u32 by = controlling_passenger(row), on = vehicle_of(row);
    const bool steered = by != kNone && entity_type::kInfo[ents_.type[by]].mob;
    const bool in_boat = on != kNone && entity::is_boat(ents_.type[on]);
    const auto fn = hooks_of(m.type).controls;
    m.disabled = UNLIKELY(fn != nullptr) ? fn(*this, row, by, in_boat) : jockeys::flags_denied(steered, in_boat);
}

// A mob at rest still thinks (docs/conventions/mob-ai.md, "At rest, with a mind"): its tick is the thought
// alone - the selectors, the controls, the body's rotation - and its body is as it was. True: the mind gave
// an input that moves, a jump, or another yRot, and the rest of this tick is the body's (tick_living).
bool Game::think_at_rest(u32 slot) {
    u32 row = ents_.by_slot(slot);
    ai::Mind& m = *mind_of_slot_[slot];
    if (UNLIKELY(laid_.slot == slot)) laid_.slot = kNone;  // (its tick begins here)
    if (UNLIKELY(ents_.sleeping(row))) {                   // (its bed may be gone: it is up then, and its tick is one in full)
        tick_lying(slot, false);
        if ((row = ents_.by_slot(slot)) == kNone) return false;
    }
    const Mover& mv = movers_[slot];
    phys::Kind own;
    const phys::Kind* kind = &phys::living_kind(ents_.type[row]);
    if (UNLIKELY(mv.own_physics)) own = phys::living_kind(ents_.type[row], physics_values(slot)), kind = &own;
    const ClassHooks& own_code = hooks_of(ents_.type[row]);
    bool picks = own_code.picks_up != nullptr;  // Mob.canPickUpLoot (of which its class is asked in its place: pick_up_loot)
    if (const entity::Cold* cold = ents_.cold(row); UNLIKELY(cold != nullptr)) {
        picks |= (cold->bits & entity::cold::kPickUpLoot) != 0;
        if (has_own_size(row, *cold)) {
            if (kind != &own) own = *kind, kind = &own;
            resize_body(row, own);
        }
    }
    // What a monster's class does before and behind its tick is done of one that stands too: the light it
    // stands in, a creeper's fuse, the sun (mob_before, mob_after) - a sniffer's: it digs where it stands -, and a strider's.
    const mobs::ClassMask classes = mobs::kMobs[mobs::kMobOf[ents_.type[row]]].classes;
    const bool before = (classes & (mobs::kClassMonster | mobs::kClassSniffer | mobs::kClassStrider)) != 0 || own_code.before;
    // (a snow golem's: its snow; an iron golem's: its anger; a camel's: a point of health now and then, and the grass; any
    // mob's that may: what lies by it; a strider's: lava bears it)
    const bool after = picks || own_code.after || base::among(mobs::kBurnInDaylight, ents_.type[row]) ||
                       (classes & (mobs::kClassMonster | mobs::kClassSnowGolem | mobs::kClassIronGolem |
                                   mobs::kClassAbstractHorse | mobs::kClassStrider)) != 0;
    u32 at = row;
    const double vel[3] = {ents_.vx[at], ents_.vy[at], ents_.vz[at]};
    if (UNLIKELY(before) && !mob_before(slot, at, m)) return false;
    if (UNLIKELY(own_code.before != nullptr && own_code.size != nullptr)) {  // (as large as that left it)
        if (kind != &own) own = *kind, kind = &own;
        resize_body(at, own);
    }
    // (Drowned.updateSwimming is of its base tick, by what it wants before it thinks - and is shown: a tick in full.)
    if (UNLIKELY(kind->water_travel == gp::kWaterSwims))
        if (const bool swims = !no_ai(at) && wants_to_swim(at, m); swims != movers_[slot].body.wants_to_swim)
            movers_[slot].body.wants_to_swim = swims, wake(slot);
    ambient_sound(at, m);
    if (UNLIKELY(mob_uses(at)) && !mob_use_tick(at, m)) return false;  // (tick_living has it in the same place)
    MobTick t = tick_of(slot, at, m, *kind);
    const float yaw = t.self.yaw;
    think(t);
    if (UNLIKELY(t.row == kNone)) return false;
    // (A goal that set its velocity - a leap - moved it, and so did what its class does ahead of its tick.)
    if (UNLIKELY(ents_.vx[t.row] != vel[0] || ents_.vy[t.row] != vel[1] || ents_.vz[t.row] != vel[2])) wake(slot);
    // (...or its class counts something down that is shown: that is its tick's, behind the move. Or something
    // woke it while it thought - a blow that threw it back.)
    // (A creaking that may not move rests on its way: what its MoveControl still wants is for later.)
    bool wakes = m.steer.moves() || m.steer.jumping || m.steer.no_jump_delay != 0 ||
                 (!ai::move_control_idle(m, t.type.move_control) && !creaking_frozen(t.row)) || movers_[slot].body.stroked ||
                 std::bit_cast<u32>(t.self.yaw) != std::bit_cast<u32>(yaw) || (m.bits & ai::kOwnStep) || !movers_[slot].asleep;
    const bool shulker = UNLIKELY(t.type.classes & mobs::kClassShulker);
    if (!wakes && !(UNLIKELY(own_code.turn_body != nullptr) && own_code.turn_body(*this, t.row, m, t.self, t.self.x, t.self.z)) &&
        !(UNLIKELY(m.bits & ai::kHasBrain) && turn_body(t.row, m, t.self)) && !shulker)
        ai::body_rotation(m, t.self, t.self.x, t.self.z);  // (it did not move: who lies down or gets up is awake of it)
    store_self(t.row, t.self);
    if (std::bit_cast<u32>(ents_.pitch[t.row]) != 0 && UNLIKELY(sleeping(t.row))) ents_.pitch[t.row] = 0.0f;
    // (The tail of Shulker.tick is run of one that rests too: it asks every tick whether it can stay. One that has
    // more to do - it is opening - is ticked in full from the next tick on.)
    if (shulker && !wakes) {
        if (UNLIKELY(picks)) mob_after(slot, t.row, m, true);
        if (shulker_step(slot, ents_.by_slot(slot), m)) wake(slot);
        return false;
    }
    // (What the sun does to one that stands - it is set alight - wakes it for its next tick; this one is over.)
    // (...and what a class's own code counts down behind its tick and is not through with.)
    if (UNLIKELY(after) && !wakes && mob_after(slot, t.row, m, picks) && own_code.after && ents_.by_slot(slot) != kNone)
        wake(slot);
    return wakes;
}

// Mob.baseTick: now and then it is heard - a draw in a thousand against a count that goes up from minus its
// class's interval ("random.nextInt(1000) < ambientSoundTime++").
void Game::ambient_sound(u32 row, ai::Mind& m) {
    if (UNLIKELY(dead_or_dying(row))) return;
    const i32 drawn = static_cast<i32>(random_int(1000));
    if (LIKELY(drawn >= m.ambient_sound_time++)) return;
    reset_ambient_sound(row, m);
    play_ambient_sound(row, m);
}

// Mob.getAmbientSoundInterval. (resetAmbientSoundTime, "ambientSoundTime = -getAmbientSoundInterval()", is called as it is heard
// for its own sake, as it is hurt - Mob.playHurtSound - and by what trades.)
i32 Game::ambient_interval(u32 row, const ai::Mind& m) const {
    const i32 interval = static_cast<i32>(mobs::kMobs[mobs::kMobOf[m.type]].ambient_interval);
    const auto fn = hooks_of(m.type).ambient_interval;
    return UNLIKELY(fn != nullptr) ? fn(*this, row, interval) : interval;
}

// Mob.playAmbientSound: "makeSound(getAmbientSound())" - of a mob that has one, with its volume and a pitch drawn
// (Game::make_sound). It does not touch ambientSoundTime: what Mob.baseTick counts is reset there, not here.
void Game::play_ambient_sound(u32 row, const ai::Mind& m) {
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m.type]];
    // Shulker.playAmbientSound: "if (!isClosed()) super.playAmbientSound()"
    if (UNLIKELY(type.classes & mobs::kClassShulker) && ents_.state(row) == 0) return;
    // getAmbientSound: its class's - or its sound variant's, a young one's where the variant has those.
    const mobs::SoundSet* set = sound_set(row);
    u32 sound = set ? set->ambient : type.ambient_sound;
    if (UNLIKELY(m.bits & ai::kHasBrain)) sound = brain_ambient_sound(row, m, sound);
    // Enderman.getAmbientSound: "isCreepy() ? SoundEvents.ENDERMAN_SCREAM : SoundEvents.ENDERMAN_AMBIENT"
    if (UNLIKELY(type.classes & mobs::kClassEnderman) && ents_.monster(row, entity::cold::kCreepy))
        sound = gen::sound::kEntityEndermanScream;
    // ZombifiedPiglin.getAmbientSound: "isAngry() ? SoundEvents.ZOMBIFIED_PIGLIN_ANGRY : SoundEvents.ZOMBIFIED_PIGLIN_AMBIENT"
    if (UNLIKELY(type.classes & mobs::kClassZombifiedPiglin) && angry(*neutral_of(m)))
        sound = gen::sound::kEntityZombifiedPiglinAngry;
    // PolarBear.getAmbientSound: "isBaby() ? SoundEvents.POLAR_BEAR_AMBIENT_BABY : SoundEvents.POLAR_BEAR_AMBIENT"
    if (UNLIKELY(type.classes & mobs::kClassPolarBear) && age_of(row) < 0) sound = gen::sound::kEntityPolarBearAmbientBaby;
    if (UNLIKELY(type.classes & mobs::kClassStrider) && strider_quiet(row, m)) return;
    if (UNLIKELY(type.classes & mobs::kClassAbstractHorse)) sound = horse_voice(row, sound);  // (mob_horse.cpp)
    if (const auto fn = hooks_of(m.type).ambient) sound = fn(*this, row, m, sound);
    if (sound != mobs::kNoSound) make_sound(row, sound);
}

// ---------------------------------------------------------------------------- who is near

// The players within two chunks of a chunk, and whether any is within eight: one walk over the players a
// chunk that asks in a tick, however many mobs of it ask. A list is made of the players' rows and of the chunk each
// is in, and of nothing else, so it stands until one of these changes: Game::move_simulation is told of every such chunk
// (a walk over a border, a teleport, a pearl in the middle of the entities' tick), and seat_player and drop_player_row
// change the rows. Whether there is anybody at all is of the game modes besides, and of who is in the level
// (set_game_mode, player_gone, take_out, show_end_credits). Each of them says so (forget_near): the first to ask in a loop
// may be a player's step, in the middle of the packets - and a "yes" that the next packet, or the portal it steps into,
// made untrue would have despawn_check find nobody, take everybody for infinitely far, and remove every mob there is.
Game::Near Game::players_near(i32 cx, i32 cz) {
    if (UNLIKELY(near_tick_ != tick_)) {
        near_tick_ = tick_;
        ++near_made_;
        near_players_.clear();
        if (near_cells_.empty()) near_cells_.resize(kNearCells);
        // (EntitySelector.NO_SPECTATORS, of the players that are in the level: is there one at all?)
        near_anybody_ = false;
        for (u32 pi = 0; pi < players_.size() && !near_anybody_; ++pi)
            near_anybody_ = !players_[pi].spectator() && !(ents_.flags[pi] & entity::flag::kGone);
    }
    NearCell& cell =
        near_cells_[(static_cast<u32>(cx) * 0x9E3779B1u ^ static_cast<u32>(cz) * 0x85EBCA6Bu) >> 22 & (kNearCells - 1)];
    if (cell.made != near_made_ || cell.cx != cx || cell.cz != cz) {
        cell.cx = cx, cell.cz = cz, cell.made = near_made_;
        cell.first = static_cast<u32>(near_players_.size());
        cell.within8 = cell.awake = false;
        const u32 np = static_cast<u32>(players_.size());
        for (u32 pi = 0; pi < np; ++pi) {
            // The chunk its view is around is the one it stands in: whatever moves a player says so (apply_view) - but for the
            // steps its client has sent in this loop, which the view follows when all of them have been read (update_views).
            // (Of one that has yet to answer a teleport it is the one it was put in, whatever its place is until then.)
            i32 px = pcx_[pi], pz = pcz_[pi];
            DCHECK(views_behind_ || players_[pi].awaiting_teleport ||
                   (px == chunk_of(ents_.x[pi]) && pz == chunk_of(ents_.z[pi])));
            if (UNLIKELY(views_behind_)) px = chunk_of(ents_.x[pi]), pz = chunk_of(ents_.z[pi]);
            const i32 dx = std::abs(px - cx), dz = std::abs(pz - cz);
            const i32 far = std::max(dx, dz);
            if (far <= 8) cell.within8 = true;
            if (far <= awake_chunks_) cell.awake = true;
            if (far <= 2) near_players_.push_back(pi);
        }
        cell.count = static_cast<u16>(near_players_.size() - cell.first);
    }
    return {{near_players_.data() + cell.first, cell.count}, cell.within8, cell.awake};
}

// Mob.checkDespawn. False: it is gone. A mob nobody has been near for a while stops strolling (noActionTime),
// and one that is not to stay goes: at once beyond its category's despawn distance, and by one draw in 800 a
// tick after 600 ticks beyond the distance it is safe within.
bool Game::despawn_check(u32 slot, u32 row, ai::Mind& m, u32 ticks) {
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m.type]];
    const ClassHooks& own_code = hooks_of(m.type);
    if (UNLIKELY(own_code.despawn != nullptr)) return own_code.despawn(*this, slot, row, m);
    if (UNLIKELY(difficulty_ == Difficulty::kPeaceful && !type.peaceful)) {
        remove_entity(slot);
        return false;
    }
    // "isPersistenceRequired() || requiresCustomPersistence()": one that rides, an enderman that carries a block, a raider of a
    // raid.
    // (Asked where it decides something: of who stays whatever its distance - an animal - hardly ever.)
    const auto persistent = [&] { return this->persistent(row); };
    // "getNearestPlayer(this, -1.0)": the nearest that is no spectator. Whoever is within 32 blocks is among the
    // players near its chunk; with none of those within 32, the nearest is further than that - and further than
    // 128 if none is within eight chunks. Only what may go asks how far exactly.
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const Near near = players_near(chunk_of(x), chunk_of(z));
    if (!near_anybody_) return true;  // "player == null": nothing more
    double nearest = std::numeric_limits<double>::infinity();
    const auto look = [&](u32 pi) {
        if (players_[pi].spectator() || (ents_.flags[pi] & entity::flag::kGone)) return;
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        nearest = std::min(nearest, dx * dx + dy * dy + dz * dz);
    };
    for (const u32 pi : near.players) look(pi);
    // "!removeWhenFarAway(distSqr)"
    const bool stays =
        UNLIKELY(own_code.stays != nullptr) ? own_code.stays(*this, row, m) : type.stays && LIKELY(!chicken_jockey(row));
    const bool may_go = !stays && !persistent();
    const double safe = static_cast<double>(type.no_despawn_distance * type.no_despawn_distance);
    if (UNLIKELY(may_go) && !(nearest < safe) && near.within8) {
        const u32 np = static_cast<u32>(players_.size());
        for (u32 pi = 0; pi < np; ++pi) look(pi);
    }
    if (UNLIKELY(may_go) && nearest > static_cast<double>(type.despawn_distance * type.despawn_distance)) {
        remove_entity(slot);
        return false;
    }
    // (PatrollingMonster.removeWhenFarAway: "!patrolling || distSqr > 16384.0" - which is further than what goes at once. One
    // that is of a raid never goes, and is persistent.)
    if (UNLIKELY(m.no_action_time > 600) && !persistent() && random_int(800) < ticks && nearest > safe && !stays &&
        !(UNLIKELY(type.classes & mobs::kClassRaider) && own<RaiderOwn>(m, mobs::kClassRaider).patrolling &&
          nearest <= 16384.0)) {
        remove_entity(slot);
        return false;
    }
    if (nearest < safe) m.no_action_time = 0;
    return true;
}

// ---------------------------------------------------------------------------- who dozes
//
// Ours, not vanilla's (the options mobs.awake_within and mobs.think; docs/conventions/mob-ai.md, "Who dozes").

// Whether a mob that rests and thinks may leave that off: nothing has touched it for a while, nobody is near, and nothing keeps
// it awake.
bool Game::may_doze(u32 slot, u32 row, const ai::Mind& m) {
    if (static_cast<i32>(static_cast<u32>(entity_tick_) - movers_[slot].awake_until) < 0) return false;
    return !players_near(chunk_of(ents_.x[row]), chunk_of(ents_.z[row])).awake && !keeps_awake(row, m);
}

// Who goes on thinking however far everybody is: who is after somebody; what is tame and free to follow whose it is, who is here
// (FollowOwnerGoal: from any distance it is put beside them); a raider, for as long as it is of a raid - which asks after it, and
// whose it is keeps it from being gone; and of whom something has to come to its end.
bool Game::keeps_awake(u32 row, const ai::Mind& m) {
    if ((UNLIKELY(m.bits & ai::kHasBrain) ? brain_target(m) : m.target) != 0) return true;
    if (UNLIKELY(is_a(m, mobs::kClassTamableAnimal)) && is_tame(row) && owner_of(row) != kNone && !kept_from_owner(row))
        return true;
    if (UNLIKELY(is_a(m, mobs::kClassRaider)) && raid_id(row) != 0) return true;
    return under_way(row, m);
}

// What is counted in a mob's own tick and has to come to its end whoever is about: a creeper's fuse once it is lit, an
// endermite's two minutes, a trap, a trader's llama - and what a class with hooks says of itself. And one tick of it, of a mob
// that is not asked what it wants (the option mobs.think); `t.row` is kNone behind it if that was its end.
bool Game::under_way(u32 row, const ai::Mind& m) const {
    if (const auto fn = hooks_of(m.type).under_way; UNLIKELY(fn != nullptr)) return fn(*this, row, m);
    if (is_a(m, mobs::kClassCreeper)) return ents_.monster(row, entity::cold::kIgnited);
    if (is_a(m, mobs::kClassEndermite)) {
        const entity::Cold* c = ents_.cold(row);
        return !(c && (c->bits & entity::cold::kPersistent));
    }
    return is_a(m, mobs::kClassAbstractHorse) && horse_under_way(row, m);
}
void Game::go_on(MobTick& t) {
    if (const auto fn = hooks_of(t.mind.type).goes_on; fn != nullptr)
        fn(t);
    else if (is_a(t.mind, mobs::kClassCreeper))
        creeper_tick(t.slot, t.row, t.mind);
    else if (is_a(t.mind, mobs::kClassEndermite))
        endermite_ages(t.slot, t.row, t.mind);
    else if (ents_.type[t.row] == entity_type::kTraderLlama)
        trader_llama_step(t.row, t.mind);
    else if (ents_.type[t.row] == entity_type::kSkeletonHorse)
        skeleton_trap_waits(t.row, t.mind);
    t.row = ents_.by_slot(t.slot);
}

void Game::doze(u32 slot) {
    Mover& mv = movers_[slot];
    DCHECK(mv.asleep && mv.dozes == kNone);
    tick_order_[mv.order] = slot | kAsleep;
    mv.dozes = static_cast<u32>(dozing_.size());
    dozing_.push_back({slot, passes_begun()});
}

// (rouse's: its entry of the list that ticks is that one's to write. Its mind may have ended by now: stop_ticking.)
void Game::doze_over(u32 slot) {
    u32& at = movers_[slot].dozes;
    if (ai::Mind* m = mind_of(slot)) idle_for(ents_.by_slot(slot), *m, passes_begun() - dozing_[at].looked);
    dozing_[at] = dozing_.back();
    movers_[dozing_[at].slot].dozes = at;
    dozing_.pop_back();
    at = kNone;
}

// Mob.serverAiStep: "++noActionTime", of so many ticks in which nobody asked it. (Of one whose tag says NoAI vanilla does not
// count: isEffectiveAi.)
void Game::idle_for(u32 row, ai::Mind& m, u32 ticks) {
    if (LIKELY(!no_ai(row))) m.no_action_time = java_add(m.no_action_time, static_cast<i32>(ticks));
}

// Those that doze, by turns, each once in kDozeTurns ticks at the least: is somebody near it by now, or is it needed? If not,
// what of its ticks the world would miss is done for all that have passed since it was looked at last: it is idle for so much
// longer, and has had as many draws to be gone for it (Mob.checkDespawn) - or else the caps would be full of those nobody sees,
// and none would come where somebody is.
void Game::tend_dozing() {
    const u32 now = passes_begun();
    for (usize left = (dozing_.size() + kDozeTurns - 1) / kDozeTurns; left > 0 && !dozing_.empty(); --left) {
        if (doze_turn_ >= dozing_.size()) doze_turn_ = 0;
        const u32 slot = dozing_[doze_turn_].slot, row = ents_.by_slot(slot);
        ai::Mind& m = *mind_of_slot_[slot];
        if (has_.think && (players_near(chunk_of(ents_.x[row]), chunk_of(ents_.z[row])).awake || keeps_awake(row, m))) {
            wake(slot);  // (the last of the list has its place in it now, and the next turn)
            continue;
        }
        const u32 passed = now - std::exchange(dozing_[doze_turn_].looked, now);
        idle_for(row, m, passed);
        if (despawn_check(slot, row, m, passed)) ++doze_turn_;
    }
}

// ---------------------------------------------------------------------------- whom it may take, what a place is worth

// LivingEntity.getVisibilityPercent(targetingEntity): how much of the range it is seen over - four fifths of it
// sneaking, and invisible seven tenths of what of its armor it wears (a tenth, at the least).
double Game::visibility_percent(u32 target, u32 by_type) const {
    double percent = 1.0;
    if (ents_.shared_flags[target] >> entity::shared_flag::kShiftKeyDown & 1) percent = percent * 0.8;  // isDiscrete
    if (ents_.shared_flags[target] >> entity::shared_flag::kInvisible & 1) {
        // getArmorCoverPercentage: of the four slots of a humanoid's armor, how many hold something.
        u32 worn = 0;
        for (u32 slot = item::equip::kFeet; slot <= item::equip::kHead; ++slot) worn += !equipment(target, slot).empty();
        float cover = static_cast<float>(worn) / 4.0f;
        if (cover < 0.1f) cover = 0.1f;
        percent = percent * (0.7 * static_cast<double>(cover));
    }
    // ...times what each stack says that lies where it is worn (MOB_VISIBILITY): a head halves it to the mob it is the head of.
    for (u32 slot = 0; slot < item::equip::kCount; ++slot)
        if (const ItemStack& worn = equipment(target, slot); UNLIKELY(!worn.empty()))
            percent = percent * item::seen_over(worn, slot, by_type);
    return std::clamp(percent, 0.0, 10.0);
}

// LivingEntity.hasLineOfSight(target): from eye to eye - each its own (Entity.getEyeY): a young one's are lower than its
// type's -, no block's collision shape in the way, and not further than 128.
bool Game::has_line_of_sight(const MobTick& t, u32 target) {
    if (const auto fn = hooks_of(t.mind.type).sees; UNLIKELY(fn != nullptr) && !fn(*this, t.row)) return false;
    const double from[3] = {t.self.x, t.self.eye_y(), t.self.z};
    const double to[3] = {ents_.x[target], ents_.y[target] + static_cast<double>(size_of(target).eyes), ents_.z[target]};
    const double dx = to[0] - from[0], dy = to[1] - from[1], dz = to[2] - from[2];
    if (std::sqrt(dx * dx + dy * dy + dz * dz) > 128.0) return false;
    return !world::clip(world_, from, to, world::ClipBlock::kCollider, world::ClipFluid::kNone).hit;
}

// LivingEntity.canBeSeenByAnyone: "!isSpectator() && isAlive()" - and ArmorStand's, in its place: "!isInvisible() &&
// !isMarker()".
bool Game::can_be_seen(u32 row) const {
    if (row < players_.size() && (players_[row].spectator() || (ents_.flags[row] & entity::flag::kGone))) return false;
    if (LIKELY(ents_.type[row] != entity_type::kArmorStand)) return alive(row);
    const entity::Cold* c = ents_.cold(row);
    return !(c && (c->bits & (entity::cold::kInvisible | entity::cold::kMarker)));
}

// TargetingConditions.test(level, targeter, target), behind its selector: not itself, somebody that can be
// seen at all (no spectator, alive), within the range times how visible it is - never under two blocks - and
// in sight. (Of what is no fight: forNonCombat - the goals that fight come with their mobs.)
bool Game::can_target(const MobTick& t, u32 target, const Targeting& how) {
    if (target == t.row) return false;
    if (!can_be_seen(target)) return false;
    // Of a fight: "targeter.canAttack(target) && !targeter.isAlliedTo(target)".
    if (how.combat && (!can_attack(t.row, target) || UNLIKELY(allied(t.row, target)))) return false;
    if (how.range > 0.0) {
        const double seen = how.test_invisible ? visibility_percent(target, t.mind.type) : 1.0;
        const double reach = std::max(how.range * seen, 2.0);
        const double dx = t.self.x - ents_.x[target], dy = t.self.y - ents_.y[target], dz = t.self.z - ents_.z[target];
        if (dx * dx + dy * dy + dz * dz > reach * reach) return false;
    }
    return !how.line_of_sight || has_line_of_sight(t, target);
}

// PathfinderMob.getWalkTargetValue(pos): what a place is worth to a mob that looks for one. An Animal's: grass
// below is ten, and else the light there ("level.getPathfindingCostFromLightLevels(pos)").
float Game::walk_target_value(u32 kind, BlockPos pos) const {
    if (kind == mobs::kWalkValueNone) return 0.0f;
    // Monster.getWalkTargetValue: "-level.getPathfindingCostFromLightLevels(pos)" - the darker, the better.
    if (kind == mobs::kWalkValueMonster) return -(light_magic(pos) - 0.5f);
    // Giant.getWalkTargetValue: "level.getPathfindingCostFromLightLevels(pos)" - the lighter, the better.
    if (kind == mobs::kWalkValueGiant) return light_magic(pos) - 0.5f;
    // Silverfish.getWalkTargetValue: "InfestedBlock.isCompatibleHostBlock(level.getBlockState(pos.below())) ? 10" - else
    // Monster's.
    if (kind == mobs::kWalkValueSilverfish)
        return infested_by_host(world_.block(pos.x, pos.y - 1, pos.z)) != world::kAir ? 10.0f : -(light_magic(pos) - 0.5f);
    // Hoglin.getWalkTargetValue: "level.getBlockState(pos.below()).is(Blocks.CRIMSON_NYLIUM) ? 10.0f : 0.0f" - behind what
    // its brain says of the place (Goals::walk_value).
    if (kind == mobs::kWalkValueHoglin)
        return world::block_of(world_.block(pos.x, pos.y - 1, pos.z)) == world::block_of(gen::block::kCrimsonNylium) ? 10.0f
                                                                                                                     : 0.0f;
    // Strider.getWalkTargetValue: "level.getBlockState(pos).getFluidState().is(FluidTags.LAVA) ? 10.0f : ..." - and else, by
    // whether it is in lava itself, less than anything (Goals::walk_value) or nought.
    if (kind == mobs::kWalkValueStrider) return world::holds_lava(world_.block(pos.x, pos.y, pos.z)) ? 10.0f : 0.0f;
    // (MushroomCow.getWalkTargetValue: mycelium, where another animal has grass.)
    const world::BlockState good = kind == mobs::kWalkValueMooshroom ? gen::block::kMycelium : gen::block::kGrassBlock;
    if (world::block_of(world_.block(pos.x, pos.y - 1, pos.z)) == world::block_of(good)) return 10.0f;
    return light_magic(pos) - 0.5f;
}

// LevelReader.getLightLevelDependentMagicValue(pos): "v = getMaxLocalRawBrightness(pos) / 15f; curved = v / (4 - 3 *
// v); Mth.lerp(dimensionType().ambientLight(), curved, 1)" - the overworld's ambient light is nought, the nether's a
// tenth, the end's a quarter: so much is left of the brightness of a place without any light.
float Game::light_magic(BlockPos pos) const {
    const float v = static_cast<float>(raw_brightness(pos)) / 15.0f;
    const float curved = v / (4.0f - 3.0f * v);
    return curved + dim_type_.ambient_light * (1.0f - curved);
}

// ---------------------------------------------------------------------------- what the game tells a mind

// LivingEntity.hurtServer: "noActionTime = 0" - a mob that is hit is one something happens to.
void Game::mind_hurt(u32 row) {
    if (ai::Mind* m = mind_of(ents_.slot[row])) m->no_action_time = 0;
}

// Mob.onAttributeUpdated, of FOLLOW_RANGE and TEMPT_RANGE (at the end of its tick: refresh_attributes): its
// navigation may look at sixteen nodes a block of the longest path it now takes.
void Game::mind_attributes(u32 row) {
    const u32 slot = ents_.slot[row];
    ai::Mind* m = mind_of(slot);
    if (!m) return;
    const float follow = static_cast<float>(ents_.attrs.value(slot, attr::kFollowRange));
    m->nav.max_visited = static_cast<i32>(std::floor(std::max(follow, m->nav.required_path_length) * 16.0f));
}

// ServerLevel.sendBlockUpdated: a block changed, and its collision shape is another - every navigation in
// progress that it is near enough to (PathNavigation.shouldRecomputePath) looks for its way again: now, if
// it last did more than twenty ticks ago, else with its next tick.
void Game::paths_near(BlockPos pos, world::BlockState old, world::BlockState now) {
    namespace st = proto::gen::state;
    // (Two states of one shape in the tables are one shape; one that is its block entity's may be any.)
    if (st::collision_of(old) == st::collision_of(now) && gen::path::kFloor[old] != gen::path::kFloorAsk &&
        gen::path::kFloor[now] != gen::path::kFloorAsk)
        return;
    walker_scratch_.assign(walkers_.begin(), walkers_.end());  // (a recomputation may end a path: the list moves)
    for (const u32 slot : walker_scratch_) {
        const u32 row = ents_.by_slot(slot);
        ai::Mind* m = mind_of(slot);
        if (row == kNone || !m) continue;
        ai::Self near{};
        near.x = ents_.x[row], near.y = ents_.y[row], near.z = ents_.z[row];
        if (!ai::nav_should_recompute(m->nav, near, pos)) continue;
        // (NodeEvaluator.prepare: "entityWidth = Mth.floor(entity.getBbWidth() + 1)", and its height so - as large as it is
        // now: a young one, a camel that lies.)
        const ai::Self self = self_of(slot, row, kind_of(slot, row));
        ai::NavEnv env = nav_env();
        ai::nav_recompute(*m, self, env);
        if (m->nav.done()) {  // (no way any more: it follows none)
            walkers_[m->walker] = walkers_.back();
            mind_of_slot_[walkers_[m->walker]]->walker = m->walker;
            walkers_.pop_back();
            m->walker = ~0u;
        }
        wake(slot);
    }
}

// ---------------------------------------------------------------------------- what an operator is told

// handleDebugSubscriptionRequest: what the player wants to be told from now on. Whether it is told is asked
// with every use (ServerPlayer.debugSubscriptions: an operator's alone).
void Game::on_debug_subscription_request(u32 pi, const sb::DebugSubscriptionRequest& r) {
    players_[pi].debug_subscriptions = r.subscriptions;
    debug_asked_ = true;
}

// ClientboundDebugEntityValuePacket of one subscription's value of a mind, to one player: goal_selectors - every
// goal of the goal selector, with its priority, whether it runs and its class's name - or entity_paths - the
// path its navigation has, as the search left it (Path.DEBUG_STREAM_CODEC). `value` false: it has none any more.
void Game::tell_mind(u32 pi, u32 row, const ai::Mind& mind, u32 subscription, bool value) {
    namespace sub = gen::debug_subscription;
    base::ByteBuf& bytes = debug_scratch_;
    bytes.clear();
    if (value && subscription == sub::kBrains) {
        brain_dump(row, mind, bytes);  // (DebugBrainDump.STREAM_CODEC: server/mobs/brains.cpp)
    } else if (value && (kOwnDebug >> subscription & 1)) {
        hooks_of(mind.type).debug(*this, row, mind, bytes);
    } else if (value && subscription == sub::kGoalSelectors) {
        const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[mind.type]];
        cb::DebugGoal goals[32];
        u32 n = 0;
        for (u32 i = 0; i < type.goal_count; ++i) {
            if (UNLIKELY(mind.absent >> i & 1)) continue;  // (one its class took away: GoalSelector.getAvailableGoals)
            const mobs::GoalRow& r = mobs::kRows[type.goals + i];
            goals[n++] = {r.priority, (mind.running[0] >> i & 1) != 0, r.name};
        }
        const std::span<const cb::DebugGoal> list{goals, n};
        bytes.commit(cb::put_debug_goals(bytes.reserve(cb::debug_goals_bound(list)), list));
    } else if (value) {
        const ai::Path& p = *mind.nav.path;
        const ai::PathDebug& d = *p.debug;
        std::vector<cb::DebugNode> nodes;
        const auto add = [&](const std::vector<ai::DebugNode>& from) {
            const usize first = nodes.size();
            for (const ai::DebugNode& n : from) nodes.push_back({n.x, n.y, n.z, n.walked, n.malus, n.closed, n.type, n.f});
            return first;
        };
        const usize path_at = add(d.nodes), open_at = add(d.open), closed_at = add(d.closed), targets_at = nodes.size();
        // (A Target is a Node that was never part of a search: its type and costs are a new node's.)
        for (const BlockPos t : d.targets) nodes.push_back({t.x, t.y, t.z, 0.0f, 0.0f, false, gen::path::kBlocked, 0.0f});
        // What the navigation did to the path since - a node in a cauldron is the cell over it (trimPath) - is in
        // the nodes it is told with: vanilla's list is the path's own.
        for (u32 i = 0; i < p.count && path_at + i < open_at; ++i) {
            const ai::PathNode& n = p.nodes()[i];
            cb::DebugNode& told = nodes[path_at + i];
            told.x = n.x, told.y = n.y, told.z = n.z, told.type = n.type;
        }
        const std::span<const cb::DebugNode> all{nodes};
        const cb::DebugPath packed{p.reached, static_cast<i32>(p.next), p.target.x, p.target.y, p.target.z,
                                   all.subspan(path_at, open_at - path_at), all.subspan(open_at, closed_at - open_at),
                                   all.subspan(closed_at, targets_at - closed_at), all.subspan(targets_at),
                                   mind.nav.max_distance_to_waypoint,
                                   // getStuckCountdown: "Math.max(100 - (this.tick - this.lastStuckCheck), 0)"
                                   std::max(java_sub(100, java_sub(mind.nav.tick, mind.nav.last_stuck_check)), 0)};
        bytes.commit(packed.encode(bytes.reserve(packed.bound())));
    }
    send(pi, cb::DebugEntityValue{ents_.net_id(row), subscription, value, {bytes.data, bytes.len}});
}

// LevelDebugSynchronizers.tick, then ServerDebugSubscribers.tick: of every mind that somebody sees, what
// changed since it was last told goes to whoever sees it and has asked. One test a loop while nobody asks.
void Game::tell_minds() {
    namespace sub = gen::debug_subscription;
    // "getNavigation().getPath()": of a mob that steers what it sits on, that one's.
    const auto whose_way = [&](const ai::Mind& m, u32 row) -> const ai::Mind& {
        return LIKELY(!ents_.mounted(row)) ? m : *mind_of(ents_.slot[walks_for(row)]);
    };
    constexpr u32 kTold = 1u << sub::kGoalSelectors | 1u << sub::kEntityPaths | 1u << sub::kBrains | kOwnDebug;
    const auto hash_of = [](const base::ByteBuf& bytes) {
        u64 hash = 0xcbf29ce484222325ull;  // (FNV-1a)
        for (usize i = 0; i < bytes.len; ++i) hash = (hash ^ bytes.data[i]) * 0x100000001b3ull;
        return hash;
    };
    const u32 np = static_cast<u32>(players_.size());
    const bool awake = debug_enabled_ != 0;
    if (UNLIKELY(awake != debug_awake_)) {
        debug_awake_ = awake;
        mind_debug_.clear();
        if (awake) {  // wakeUp: whatever a player sees is registered
            mind_debug_.resize(ents_.slot_count());
            for (const ai::Mind* m : minds_) {
                MindDebug& d = mind_debug_[m->slot];
                d.viewers = static_cast<u16>(tracker_.viewers(ents_.by_slot(m->slot)));
                d.registered = d.viewers > 0;
            }
        } else {
            for (u32 pi = 0; pi < np; ++pi) players_[pi].debug_told = 0;
        }
    }
    if (UNLIKELY(awake)) {
        if (mind_debug_.size() < ents_.slot_count()) mind_debug_.resize(ents_.slot_count());
        // TrackingDebugSynchronizer.tick: who is subscribed now - an operator, asked with every use - and was
        // not, is told what was last told of everything it sees (addSubscriber: sendInitialEntity).
        u32 subscribed = 0;
        for (u32 pi = 0; pi < np; ++pi) {
            Player& p = players_[pi];
            const u32 wants = find_op(ents_.uuid[pi]) != kNone ? p.debug_subscriptions & kTold : 0;
            const u32 fresh = wants & ~p.debug_told;
            p.debug_told = wants;
            subscribed |= wants;
            if (LIKELY(!fresh)) continue;
            for (const ai::Mind* m : minds_) {
                const u32 row = ents_.by_slot(m->slot);
                const MindDebug& d = mind_debug_[m->slot];
                if (!d.registered || !tracker_.sees(pi, row)) continue;
                if ((fresh >> sub::kGoalSelectors & 1) && d.goals_told) tell_mind(pi, row, *m, sub::kGoalSelectors, true);
                if (const ai::Mind& way = whose_way(*m, row);
                    (fresh >> sub::kEntityPaths & 1) && d.path != 0 && way.nav.path && way.nav.path->debug)
                    tell_mind(pi, row, way, sub::kEntityPaths, true);
                if ((fresh >> sub::kBrains & 1) && d.brain_told) tell_mind(pi, row, *m, sub::kBrains, true);
                if ((fresh & kOwnDebug) && d.own_told) {
                    debug_scratch_.clear();
                    const u32 its = hooks_of(m->type).debug(*this, row, *m, debug_scratch_);
                    if (fresh >> its & 1) tell_mind(pi, row, *m, its, true);
                }
            }
        }
        // pollAndSendUpdates: a value that is not the one last told is told. An entity is registered anew when a
        // player comes to see it - then it is told again, whatever was told - and no more once one stops seeing it
        // (ChunkMap.TrackedEntity.updatePlayer, removePlayer: registerEntity, dropEntity).
        for (const ai::Mind* m : minds_) {
            const u32 row = ents_.by_slot(m->slot);
            MindDebug& d = mind_debug_[m->slot];
            const u16 viewers = static_cast<u16>(tracker_.viewers(row));
            if (viewers > d.viewers)
                d = {.registered = true};
            else if (viewers < d.viewers)
                d.registered = false;
            d.viewers = viewers;
            if (!d.registered || !subscribed) continue;
            u32 changed = 0;
            if ((subscribed >> sub::kGoalSelectors & 1) && (!d.goals_told || d.goals != m->running[0] || d.absent != m->absent)) {
                d.goals = m->running[0], d.absent = m->absent, d.goals_told = true;
                changed |= 1u << sub::kGoalSelectors;
            }
            bool has_path = false;
            const ai::Mind& way = whose_way(*m, row);
            if (subscribed >> sub::kEntityPaths & 1) {
                // Mob.registerDebugValues: "path != null && path.debugData() != null ? new DebugPathInfo(path.copy(),
                // getMaxDistanceToWaypoint()) : null" - and Path.equals: the same search, as far along.
                const ai::Path* p = way.nav.path;
                has_path = p && p->debug;
                const u64 id = has_path ? p->debug->id : 0;
                const u32 next = has_path ? p->next : 0;
                const float distance = has_path ? way.nav.max_distance_to_waypoint : 0.0f;
                if (id != d.path || next != d.path_next || distance != d.path_distance) {
                    d.path = id, d.path_next = next, d.path_distance = distance;
                    changed |= 1u << sub::kEntityPaths;
                }
            }
            // Mob.registerDebugValues: "if (!brain.isBrainDead()) register(BRAINS, () -> DebugBrainDump.takeBrainDump(...))"
            // - a record of strings, another whenever any of them is (a memory that runs out is told with the game's
            // time: every tick).
            if ((subscribed >> sub::kBrains & 1) && (m->bits & ai::kHasBrain)) {
                debug_scratch_.clear();
                brain_dump(row, *m, debug_scratch_);
                const u64 hash = hash_of(debug_scratch_);
                if (!d.brain_told || hash != d.brain) {
                    d.brain = hash, d.brain_told = true;
                    changed |= 1u << sub::kBrains;
                }
            }
            // ...and what its class registers by itself (Breeze.registerDebugValues).
            if (const auto fn = hooks_of(m->type).debug; (subscribed & kOwnDebug) && fn != nullptr) {
                debug_scratch_.clear();
                const u32 its = fn(*this, row, *m, debug_scratch_);
                const u64 hash = hash_of(debug_scratch_);
                if ((subscribed >> its & 1) && (!d.own_told || hash != d.own)) {
                    d.own = hash, d.own_told = true;
                    changed |= 1u << its;
                }
            }
            if (LIKELY(!changed)) continue;
            for (u32 pi = 0; pi < np; ++pi) {
                const u32 told = players_[pi].debug_told & changed;
                if (!told || !tracker_.sees(pi, row)) continue;
                if (told >> sub::kGoalSelectors & 1) tell_mind(pi, row, *m, sub::kGoalSelectors, true);
                if (told >> sub::kEntityPaths & 1) tell_mind(pi, row, way, sub::kEntityPaths, has_path);
                if (told >> sub::kBrains & 1) tell_mind(pi, row, *m, sub::kBrains, true);
                if (const u32 its = told & kOwnDebug; its != 0)  // (one: a class registers one)
                    tell_mind(pi, row, *m, static_cast<u32>(std::countr_zero(its)), true);
            }
        }
    }
    // ServerDebugSubscribers.tick, behind the level's: what anybody is subscribed to, for the next loop - and for
    // a search, which keeps what it looked at only while somebody is told of paths (PathFinder.captureDebug).
    // (Asked again every loop for as long as a player has asked for anything: one that is made an operator later
    // is told from then on.)
    u32 enabled = 0;
    bool asked = false;
    for (u32 pi = 0; pi < np; ++pi) {
        if (LIKELY(players_[pi].debug_subscriptions == 0)) continue;
        asked = true;
        if (find_op(ents_.uuid[pi]) != kNone) enabled |= players_[pi].debug_subscriptions;
    }
    debug_enabled_ = enabled;
    debug_asked_ = asked;
}

// ---------------------------------------------------------------------------- a fight: whom it is after

// Mob.canAttack(target), with LivingEntity's and what it asks of its target (canBeSeenAsEnemy): no ghast, no
// player while the game is peaceful or who cannot be hurt (Player.canBeSeenAsEnemy: its abilities), nothing a tag
// made invulnerable, no spectator, nothing dead. IronGolem.canAttack, before it: "if (isPlayerCreated() &&
// target.is(EntityType.PLAYER)) return false; if (target.is(EntityType.CREEPER)) return false".
bool Game::can_attack(u32 row, u32 target) const {
    // TamableAnimal.canAttack, before it: "if (isOwnedBy(target)) return false".
    if (UNLIKELY(entity::is_tamable(ents_.type[row])) && owned_by(row, target)) return false;
    if (const auto fn = hooks_of(ents_.type[row]).can_attack; UNLIKELY(fn != nullptr))
        if (const Answer says = fn(*this, row, target); says != Answer::kSuper) return says == Answer::kYes;
    if (UNLIKELY(ents_.type[row] == entity_type::kIronGolem) &&
        ((target < players_.size() && player_created(row)) || ents_.type[target] == entity_type::kCreeper))
        return false;
    // AbstractIllager.canAttack, before it: "if (target instanceof AbstractVillager && target.isBaby()) return false".
    if (UNLIKELY(ents_.type[target] == entity_type::kVillager || ents_.type[target] == entity_type::kWanderingTrader) &&
        listed(mobs::kIllagers, ents_.type[row]) && age_of(target) < 0)
        return false;
    if (ents_.type[target] == entity_type::kGhast) return false;
    if (const auto fn = hooks_of(ents_.type[target]).seen_as_enemy; UNLIKELY(fn != nullptr) && !fn(*this, target)) return false;
    if (target < players_.size()) {
        if (difficulty_ == Difficulty::kPeaceful) return false;
        const Player& p = players_[target];
        if ((p.abilities().flags & Abilities::kInvulnerable) || p.spectator() || (ents_.flags[target] & entity::flag::kGone))
            return false;
    }
    if (const entity::Cold* c = ents_.cold(target);
        UNLIKELY(c != nullptr) && ((c->bits & entity::cold::kInvulnerable) || safe_for(target) > 0))
        return false;
    return living(target) && health(target) > 0.0f;  // isAlive
}

// Mob.getTarget: "asValidTarget(target)" with every asking - one that is gone, dead, or has become somebody it
// may not attack (a player who is given everything) is no target any more. kNone: none.
u32 Game::target_of(u32 row, const ai::Mind& m) const {
    // (Of a class whose getTarget is getTargetFromBrain - a zoglin's: the one its brain is after.)
    const u64 after = UNLIKELY(m.bits & ai::kHasBrain) ? brain_target(m) : m.target;
    if (LIKELY(after == 0)) return kNone;
    const u32 target = ents_.resolve(after);
    if (target == kNone || !can_attack(row, target)) return kNone;
    if (target < players_.size() && players_[target].instabuild()) return kNone;  // "player.isCreative() || isSpectator()"
    return target;
}

// Mob.setTarget(target): one it may attack, or none (kNone). (Creeper.setTarget: it is never after a goat.)
void Game::set_target(u32 row, ai::Mind& m, u32 target) {
    if (target != kNone && ents_.type[target] == entity_type::kGoat && is_a(m, mobs::kClassCreeper)) return;
    const ClassHooks& own_code = hooks_of(m.type);
    if (UNLIKELY(own_code.set_target != nullptr)) own_code.set_target(*this, row, m, target);
    // ZombifiedPiglin.setTarget, before Mob's: by whom it was after until now.
    if (UNLIKELY(is_a(m, mobs::kClassZombifiedPiglin))) zombified_piglin_set_target(row, m, target);
    m.target = 0;
    if (target != kNone && can_attack(row, target) && !(target < players_.size() && players_[target].instabuild()))
        m.target = ents_.handle(target);
    if (m.target != 0) stir(m.slot);  // (whom another calls to it)
    // Enderman.setTarget, behind Mob's: by whether it was given one - not by whether that one is one it may be after.
    if (UNLIKELY(is_a(m, mobs::kClassEnderman))) enderman_set_target(row, m, target != kNone);
}

// LivingEntity.resolveMobResponsibleForDamage: what lives and hurt it is remembered - "setLastHurtByMob" - unless
// the damage is of a kind that angers nobody, or a charge of wind on one it does not turn against who shot it.
void Game::hurt_by_mob(u32 row, const DamageSource& source) {
    if (source.cause == entity::kNoEntity) return;
    const u32 by = ents_.by_slot(source.cause);
    if (by == kNone || !living(by) || source.is(dmg::kTagNoAnger)) return;
    if (UNLIKELY(source.type == dmg::kWindCharge) && base::among(mobs::kNoAngerFromWindCharge, ents_.type[row])) return;
    entity::Vitals& v = vitals_of(row);
    v.by_mob = refer_to(by);
    v.by_mob_tick = tick_count(row);
    if (const auto fn = hooks_of(ents_.type[row]).hurt_by; UNLIKELY(fn != nullptr)) fn(*this, row, by);
}

// Whether `by` is a player that died and came back less than `ago` ticks of `row` ago: vanilla has another ServerPlayer of it
// then, and what `row` remembers is the one that is dead.
bool Game::back_since(u32 by, u32 row, i32 ago) const {
    if (by >= players_.size() || players_[by].back_pass == kNever) return false;
    // (By the clock its ticks are counted by: a player ticks in a game that stands still, too.)
    const Player& p = players_[by];
    return static_cast<i64>(row < players_.size() ? tick_ - p.back_tick : entity_tick_ - p.back_pass) < ago;
}

// LivingEntity.getLastHurtByMob: who hurt it last, for a hundred of its ticks and for as long as that lives
// (baseTick: "if (!hurtByMob.isAlive() || tickCount - lastHurtByMobTimestamp > 100) setLastHurtByMob(null)"). One that is
// not here is nobody until it is: vanilla keeps the reference of such a one past the hundred ticks, and drops it with the
// tick that finds it - so nobody after them is looked for. Nothing counts here, and whoever has its answer asks no more
// (HurtByTargetGoal): so one that is dead is dropped as it is found so, and a player that has come back from it since the
// hit is one that a tick of this entity found dead. (Whoever died and is gone is nobody by itself.)
u32 Game::last_hurt_by_mob(u32 row) {
    const u32 slot = ents_.slot[row];
    if (slot >= movers_.size()) return kNone;
    entity::Vitals& v = movers_[slot].vitals;
    const i32 ago = java_sub(tick_count(row), v.by_mob_tick);
    if (LIKELY(!v.by_mob.some) || ago > 100) return kNone;
    const u32 by = referred(v.by_mob, true);
    if (by == kNone || !living(by)) return kNone;  // (getLivingEntity: what a tag named and does not live is nobody)
    if (UNLIKELY(!(health(by) > 0.0f) || back_since(by, row, ago))) {
        v.by_mob = {};
        return kNone;
    }
    return in_level(by);
}
// ...where that one is in no row here, and may be in another dimension: "level.getEntityInAnyDimension". Null: nobody is.
const entity::Ref* Game::hurt_from_elsewhere(u32 row) {
    const u32 slot = ents_.slot[row];
    if (slot >= movers_.size()) return nullptr;
    entity::Vitals& v = movers_[slot].vitals;
    if (!v.by_mob.some || java_sub(tick_count(row), v.by_mob_tick) > 100) return nullptr;
    return referred(v.by_mob, true) == kNone ? &v.by_mob : nullptr;
}

// Sensing.hasLineOfSight(target): asked once a tick of each it is asked of - of the one last asked about, here.
bool Game::sees(MobTick& t, u32 target) {
    const u32 slot = ents_.slot[target];
    if (t.seen_slot == slot) return t.seen;
    t.seen_slot = slot;
    return t.seen = has_line_of_sight(t, target);
}

// Mob.isWithinMeleeAttackRange(target): its box - as wide as what it sits on, too (getAttackBoundingBox) -, wider all round by
// DEFAULT_ATTACK_REACH ("Math.sqrt(2.04f) - 0.6f") or by how far what it uses, or else holds, reaches (getActiveItem's
// ATTACK_RANGE: a spear, a mob_factor of it), touches the target's - and not from nearer than that thing's least reach. Of one
// that sits on something the target's is what of it is over its seat (LivingEntity.getHitbox).
bool Game::within_melee_range(const MobTick& t, u32 target) const {
    static const double kFist = std::sqrt(2.0399999618530273) - 0.6000000238418579;
    double reach = kFist, least = 0.0;
    constexpr u8 kInOffhand = entity::living_flag::kUsingItem | entity::living_flag::kOffHand;
    const bool off = (ents_.living_flags[t.row] & kInOffhand) == kInOffhand;
    gen::combat::Range own_range;
    if (const ItemStack& active = equipment(t.row, off ? item::equip::kOffhand : item::equip::kMainhand); !active.empty())
        if (const gen::combat::Range* r = item::attack_range_of(active, own_range)) {
            reach = static_cast<double>(r->max_reach * r->mob_factor);
            least = static_cast<double>(r->min_reach * r->mob_factor);
        }
    world::Aabb own = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
    if (const u32 on = vehicle_of(t.row); UNLIKELY(on != kNone)) {
        const world::Aabb mount = box_of(on);
        for (const u32 a : {0u, 2u})
            own.min[a] = std::min(own.min[a], mount.min[a]), own.max[a] = std::max(own.max[a], mount.max[a]);
    }
    world::Aabb its = box_of(target);
    if (const u32 on = vehicle_of(target); UNLIKELY(on != kNone)) {
        double seat[3];
        seat_of(on, target, seat);
        its.min[1] = std::max(seat[1], its.min[1]);
    }
    const auto of_its_class = hooks_of(t.mind.type).attack_box;
    const auto reaches = [&](double by) {
        world::Aabb box = world::inflated(own, by, 0.0, by);
        if (UNLIKELY(of_its_class != nullptr)) of_its_class(*this, t.row, box);
        return world::intersects(box, its);
    };
    return reaches(reach) && !(least > 0.0 && reaches(least));
}

// Mob.setAggressive: the bit of DATA_MOB_FLAGS_ID a client raises its arms for.
void Game::set_aggressive(u32 row, bool on) {
    ents_.set_monster(row, entity::cold::kAggressive, on, gen::entity_data::mob::kMobFlags);
}

// Mob.swingForAttack(MAIN_HAND): "swing(hand, getItemInHand(hand).getAttackAnimation(), false)" - whoever sees it
// is told, unless the arm is in the first half of a swing (a mob hits once a second: one that `/swing` began).
void Game::mob_swing(u32 row) {
    swing(row, cb::SwingAnimation::kMainHand, equipment(row, item::equip::kMainhand).attack_swing(), false);
}

// RangedAttackMob.performRangedAttack(target, power), the class's own - what a RangedAttackGoal and a
// RangedBowAttackGoal end in. (gen_mobs.RANGED_ATTACKERS: a mob with one of those goals is of one of these classes - or of one
// whose hooks have it.)
void Game::perform_ranged_attack(MobTick& t, u32 target, float power) {
    if (const auto fn = hooks_of(t.mind.type).ranged) return fn(t, target, power);
    if (t.type.classes & mobs::kClassSnowGolem) return snow_golem_throw(t, target);  // (server/mobs/mob_snow_golem.cpp)
    if (t.type.classes & mobs::kClassAbstractSkeleton) return ranged_attack(t, target, power);  // (mob_monsters.cpp)
    if (t.type.classes & mobs::kClassLlama) return llama_spit(t, target);                       // (mob_llama.cpp)
    DCHECK(false);
}

// Mob.doHurtTarget(level, target): its ATTACK_DAMAGE, as what it holds leaves it, by the damage type of what it
// holds or as a mob's attack; a hit that came through throws the target the way the mob faces by half its
// ATTACK_KNOCKBACK - and slows the mob - and sets off what the enchantments of either side do about a hit. Then
// its class's: a zombie that burns may set alight what it hits with an empty hand. True: the hit came through.
// (What it holds does not wear: ItemStack.postHurtEnemy is a player's.)
bool Game::mob_attack(MobTick& t, u32 target) {
    const auto fn = hooks_of(t.mind.type).attack;
    return UNLIKELY(fn != nullptr) ? fn(t, target) : hurt_target(t, target);
}

// ...of the classes that have no hook for it: Mob.doHurtTarget, with what is a class's own by its bit.
bool Game::hurt_target(MobTick& t, u32 target) {
    if (t.type.classes & mobs::kClassCreeper) return true;  // Creeper.doHurtTarget: "return true" - its blow is its blast
    if (t.type.classes & mobs::kClassZoglin) return zoglin_attack(t, target);         // (its own: server/mobs/mob_hoglins.cpp)
    if (t.type.classes & mobs::kClassHoglin) return hoglin_attack(t, target);         // (likewise)
    if (t.type.classes & mobs::kClassIronGolem) return iron_golem_attack(t, target);  // (its own: mob_iron_golem.cpp)
    // Creaking.doHurtTarget, before Mob's: "if (!(target instanceof LivingEntity)) return false; ... broadcastEntityEvent(this,
    // 4)".
    const bool creaking = UNLIKELY(t.type.classes & mobs::kClassCreaking);
    if (creaking) {
        if (!living(target)) return false;
        entity_event(t.row, 4);
    }
    const u32 slot = t.slot;
    const entity::Handle victim = ents_.handle(target);
    float damage = static_cast<float>(ents_.attrs.value(slot, attr::kAttackDamage));
    const ItemStack weapon = equipment(t.row, item::equip::kMainhand);  // getWeaponItem (a copy: a hit may move what holds it)
    // ItemStack.getDamageSource(mob): its DAMAGE_TYPE, else its class's - a mace's, of who comes down on what it hits, as a fox
    // does that pounces -, else "damageSources().mobAttack(mob)".
    const bool mace = !weapon.empty() && weapon.info().kind == gen::item_kind::kMace;
    DamageSource source;
    const u32 of_item = item::damage_type_of(weapon);
    source.type = of_item != item::kHoldersOwn         ? of_item
                  : UNLIKELY(mace) && can_smash(t.row) ? static_cast<u32>(dmg::kMaceSmash)
                                                       : static_cast<u32>(dmg::kMobAttack);
    source.cause = source.direct = slot;
    const item::Hit who{ents_.type[target], t.mind.type, t.mind.type};
    damage = Enchants::damage(*this, weapon, who, target, source, damage);  // EnchantmentHelper.modifyDamage
    if (UNLIKELY(mace))
        damage = damage + mace_bonus(t.row, weapon, who, target, source);  // Item.getAttackDamageBonus: a mace's alone
    const bool was_hurt = hurt(target, source, damage);
    if (UNLIKELY((t.row = ents_.by_slot(slot)) == kNone)) return was_hurt;
    target = ents_.resolve(victim);
    if (!was_hurt) {
        post_piercing_attack(t.row);
        t.row = ents_.by_slot(slot);  // (what a lunge of a data pack's does may move it, or leave nothing of it)
        return false;
    }
    // causeExtraKnockback(target, getKnockback(target, source), ...)
    const float base_thrown = static_cast<float>(ents_.attrs.value(slot, attr::kAttackKnockback));
    const float thrown = Enchants::knockback(*this, weapon, who, target, source, base_thrown) / 2.0f;
    if (thrown > 0.0f && target != kNone && living(target)) {
        const double yaw = static_cast<double>(t.self.yaw * 0.017453292f);
        knockback(target, static_cast<double>(thrown), static_cast<double>(phys::mth_sin(yaw)),
                  static_cast<double>(-phys::mth_cos(yaw)), {&source, damage, true});
        ents_.vx[t.row] = ents_.vx[t.row] * 0.6, ents_.vz[t.row] = ents_.vz[t.row] * 0.6;
    }
    if (UNLIKELY(mace) && target != kNone && living(target))
        mace_hurt_enemy(t.row, victim);  // "weaponItem.hurtEnemy(livingTarget, this)"
    // "EnchantmentHelper.doPostAttackEffects(level, target, damageSource)": thorns, a weapon that sets alight.
    post_attack_effects(victim, source, &weapon);
    if (UNLIKELY((t.row = ents_.by_slot(slot)) == kNone)) return true;
    hurt_somebody(t.row, ents_.resolve(victim));                         // "setLastHurtMob(target)"
    if (creaking) make_sound(t.row, gen::sound::kEntityCreakingAttack);  // Creaking.playAttackSound (Mob's own is nothing)
    if (const auto fn = hooks_of(t.mind.type).attack_sound; UNLIKELY(fn != nullptr)) fn(*this, t.row);
    post_piercing_attack(t.row);  // (the last of it, whether or not the hit did anything: a spear that lunges)
    if (UNLIKELY((t.row = ents_.by_slot(slot)) == kNone)) return true;
    // Zombie.doHurtTarget: "if (getMainHandItem().isEmpty() && isOnFire() && random.nextFloat() < difficulty * 0.3f)
    // target.igniteForSeconds(2 * (int) difficulty)" - by how hard the place it stands in is.
    if ((t.type.classes & mobs::kClassZombie) && weapon.empty()) {
        const phys::Body& body = movers_[slot].body;
        const BlockPos at{floor_i(t.self.x), floor_i(t.self.y), floor_i(t.self.z)};
        if (body.fire_ticks > 0 && !body.fire_immune) {
            const float hard = effective_difficulty(at);
            if (random_float() < hard * 0.3f && (target = ents_.resolve(victim)) != kNone)
                ignite(target, static_cast<float>(2 * static_cast<i32>(hard)));
        }
        // Husk.doHurtTarget, behind Zombie's: "if (result && getMainHandItem().isEmpty() && target instanceof LivingEntity)
        // livingEntity.addEffect(new MobEffectInstance(MobEffects.HUNGER, 140 * (int) difficulty), this)" - seven seconds
        // a whole step of the difficulty of where it stands (none at all where that is under one).
        if ((t.type.classes & mobs::kClassHusk) && (target = ents_.resolve(victim)) != kNone && living(target)) {
            const i32 ticks = 140 * static_cast<i32>(effective_difficulty(at));
            add_effect(target, entity::Effect{ticks, static_cast<u8>(gen::effect::kHunger), 0}, slot);
        }
    }
    // WitherSkeleton.doHurtTarget, behind Mob's: "if (target instanceof LivingEntity) livingEntity.addEffect(new
    // MobEffectInstance(MobEffects.WITHER, 200), this)".
    if ((t.type.classes & mobs::kClassWitherSkeleton) && (target = ents_.resolve(victim)) != kNone && living(target))
        add_effect(target, entity::Effect{200, static_cast<u8>(gen::effect::kWither), 0}, slot);
    // CaveSpider.doHurtTarget: "if (target instanceof LivingEntity) { poisonTime = NORMAL ? 7 : HARD ? 15 : 0; if
    // (poisonTime > 0) addEffect(new MobEffectInstance(MobEffects.POISON, poisonTime * 20, 0), this) }" - by the
    // world's difficulty, not the place's.
    if ((t.type.classes & mobs::kClassCaveSpider) && (target = ents_.resolve(victim)) != kNone && living(target)) {
        const i32 seconds = difficulty_ == Difficulty::kNormal ? 7 : difficulty_ == Difficulty::kHard ? 15 : 0;
        if (seconds > 0) add_effect(target, entity::Effect{seconds * 20, static_cast<u8>(gen::effect::kPoison), 0}, slot);
    }
    return true;
}

// GoalSelector.removeGoal, of a goal its class takes away while it lives: stopped if it runs, and not there.
void Game::remove_goal(MobTick& t, u32 goal) {
    ai::Mind& m = t.mind;
    if (m.running[0] >> goal & 1) {
        m.running[0] &= ~(1u << goal);
        const mobs::GoalRow& row = mobs::kRows[t.type.goals + goal];
        if (const auto fn = kGoalOps[row.kind].stop) fn(t, row, m.state() + layout().offset[t.type.goals + goal]);
    }
    m.absent |= 1u << goal;
}

// ---------------------------------------------------------------------------- the light, the sky, how hard a place is

// Entity.getLightLevelDependentMagicValue: of the block its eyes are in (nought where its chunk is not there). A
// blaze's is its own: "return 1.0f".
float Game::brightness_of(u32 row) const {
    if (const auto fn = hooks_of(ents_.type[row]).brightness; UNLIKELY(fn != nullptr)) return fn(*this, row);
    if (UNLIKELY(ents_.type[row] == entity_type::kBlaze)) return 1.0f;
    const PoseSize size = size_of(row);
    const BlockPos eyes{floor_i(ents_.x[row]), floor_i(ents_.y[row] + static_cast<double>(size.eyes)), floor_i(ents_.z[row])};
    return world_.find(eyes.x >> 4, eyes.z >> 4) ? light_magic(eyes) : 0.0f;
}

// BlockAndLightGetter.canSeeSky(pos): "getBrightness(LightLayer.SKY, pos) >= 15".
bool Game::sees_sky(BlockPos pos) const {
    return world_.has_skylight() && world_.light().light(world::LightEngine::kSky, pos.x, pos.y, pos.z) >= 15;
}

// Level.isBrightOutside: "!dimensionType().hasFixedTime() && skyDarken < 4" - never in the nether nor the end, whatever
// the clock they share with the overworld says.
bool Game::bright_outside() const { return !dim_type_.fixed_time && sky_darken_ < 4; }

// EnvironmentAttributes.MONSTERS_BURN: not by itself, and where there is a day while its timeline says so
// (gen::mobs::kBurnFrom) - never in the end, under whose sky it is as bright as on any day.
bool Game::monsters_burn(BlockPos pos) const {
    if (UNLIKELY(places_ != nullptr)) return says(of_place::kGameplayMonstersBurn, pos) != 0;
    if (!dim_type_.has_day) return false;
    const i64 day = clocks_[reg::world_clock::kOverworld].total_ticks % 24000;
    return day >= mobs::kBurnFrom || day < mobs::kBurnUntil;
}

// DimensionType.MOON_BRIGHTNESS_PER_PHASE, by the phase the timeline `moon` names: a day each, the full one first - and where
// that timeline does not run it is always the full one (EnvironmentAttributes.MOON_PHASE: its default).
float Game::moon_brightness(BlockPos pos) const {
    static constexpr float kMoon[8] = {1.0f, 0.75f, 0.5f, 0.25f, 0.0f, 0.25f, 0.5f, 0.75f};
    if (UNLIKELY(places_ != nullptr)) return kMoon[says(of_place::kVisualMoonPhase, pos) & 7];
    if (!dim_type_.has_moon) return kMoon[0];
    const i64 total = clocks_[reg::world_clock::kOverworld].total_ticks;
    return kMoon[((total % 192000) + 192000) % 192000 / 24000];
}

// ServerLevel.getCurrentDifficultyAt(pos).getEffectiveDifficulty() - DifficultyInstance.calculateDifficulty: the
// difficulty's number times a scale that grows with the age of the world (from its third day to its sixtieth)
// and with the moon, and with how long players have been about the place (Chunk::inhabited). Where the chunk is not there,
// neither of these two is asked: "localTime = 0; moonBrightness = 0.0f".
float Game::effective_difficulty(BlockPos pos) const {
    if (difficulty_ == Difficulty::kPeaceful) return 0.0f;
    const i64 total = clocks_[reg::world_clock::kOverworld].total_ticks;
    float scale = 0.75f;
    const float global = hit::clamp((static_cast<float>(total) + -72000.0f) / 1440000.0f, 0.0f, 1.0f) * 0.25f;
    scale = scale + global;
    float local = 0.0f;
    const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
    const float here = chunk ? static_cast<float>(chunk->inhabited) : 0.0f;
    local = local + hit::clamp(here / 3600000.0f, 0.0f, 1.0f) * (difficulty_ == Difficulty::kHard ? 1.0f : 0.75f);
    local = local + hit::clamp((chunk ? moon_brightness(pos) : 0.0f) * 0.25f, 0.0f, global);
    if (difficulty_ == Difficulty::kEasy) local = local * 0.5f;
    scale = scale + local;
    return static_cast<float>(static_cast<i32>(difficulty_)) * scale;
}

// DifficultyInstance.getSpecialMultiplier: nought below an effective difficulty of two, one above four.
float Game::special_multiplier(BlockPos pos) const {
    const float hard = effective_difficulty(pos);
    if (hard < 2.0f) return 0.0f;
    if (hard > 4.0f) return 1.0f;
    return (hard - 2.0f) / 2.0f;
}

// How many there are of these entity types, of what a search over the living would find at all: whom nobody
// is after - no golem, no turtle anywhere - is not looked for.
u32 Game::count_of_types(std::span<const unsigned short> types) const {
    u32 n = 0;
    for (const unsigned short type : types) n += type < type_counts_.size() ? type_counts_[type] : 0;
    return n;
}

}  // namespace server
