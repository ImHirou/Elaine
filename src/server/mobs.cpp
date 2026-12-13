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
// with no game; the goals are server/goals_*.cpp. Whose turn it is, is server/physics.cpp's (tick_living).
//
// What is NOT here:
//   * a mob that rides or is ridden, or is on a leash (Mob.updateControlFlags disables nothing; no home);
//   * Sensing: whether a target is seen is asked when it is asked, and not kept for the tick;
//   * a target's mob_visibility (a head that is worn hides its wearer from the mob it is of) - no mob that
//     thinks is one an item names;
//   * minds packed in the order of creation: a mind takes the place of one of its type that is gone.
//
// A mob whose tag says NoAI has a mind like any other - its goals are told to an operator, it is heard, it
// may be gone for being far away - and is never asked what it wants (Mob.isEffectiveAi), nor moved.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "server/goals.hpp"

#include "ai/control.hpp"
#include "base/aligned.hpp"
#include "world/block.hpp"

#include PROTO_GEN_BLOCK_DATA_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace gp = proto::gen::physics;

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
            rows[i] = {r.priority, r.flags, (r.bits & mobs::kRowEveryTick) != 0, true, (r.bits & mobs::kRowLeftOut) != 0};
        }
        for (usize t = 0; t < kTypes; ++t) {
            const mobs::Mob& m = mobs::kMobs[t];
            usize at = own_offset(m.classes);  // (behind what its classes keep of their own: goals.hpp)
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
    u32 first;  // of the selector's rows in gen::mobs::kRows
    ALWAYS_INLINE const mobs::GoalRow& row(u32 r) const { return mobs::kRows[first + r]; }
    ALWAYS_INLINE void* state(u32 r) const { return t.mind.state() + layout().offset[first + r]; }
    bool can_use(u32 r) { return kGoalOps[row(r).kind].can_use(t, row(r), state(r)); }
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
    const auto made = [&](u32 first, u32 count) {
        for (u32 i = first; i < first + count; ++i)
            if (const auto fn = kGoalOps[mobs::kRows[i].kind].made) fn(*m, mobs::kRows[i]);
    };
    made(type.goals, type.goal_count);
    made(type.targets, type.target_count);
    m->index = static_cast<u32>(minds_.size());
    minds_.push_back(m);
    mind_of_slot_[slot] = m;
    mob_made(*m);  // (what its classes' constructors do: server/mob_animals.cpp)
    wake(slot);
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
    minds_[m->index] = minds_.back();
    minds_[m->index]->index = m->index;
    minds_.pop_back();
    mind_of_slot_[slot] = nullptr;
    if (slot < mind_debug_.size()) mind_debug_[slot] = {};
    mind_free_[mobs::kMobOf[m->type]].push_back(m);
    wake(slot);
}

// ---------------------------------------------------------------------------- what a mind reads of its mob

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
    s.in_water = mv.body.in_water;
    s.in_lava = !mv.body.first_tick && mv.body.lava_height > 0;  // Entity.isInLava
    // Mob.getMaxFallDistance, of one that has no target: getComfortableFallDistance(0), "Mth.floor(0 + 3.0f)".
    s.max_fall = 3;
    s.malus = mobs::kMalus[mobs::kMalusRow[type]];
    // CollisionContext.of(mob), of what a block asks of it (phys: who_of).
    s.who.somebody = true;
    s.who.bottom = s.y;
    s.who.snow = mv.body.fall_distance > 2.5                 ? world::Who::kSnowFalling
                 : kind.snow_walker || mv.body.leather_boots ? world::Who::kSnowAbove
                                                             : world::Who::kSnowNone;
    s.max_head_x = mob.max_head_x, s.max_head_y = mob.max_head_y, s.head_rot_speed = mob.head_rot_speed;
    return s;
}

ai::NavEnv Game::nav_env() {
    return {world_, path_scratch_, path_pool_, static_cast<i64>(time_),
            (debug_enabled_ >> gen::debug_subscription::kEntityPaths & 1) != 0};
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
    const bool had_path = !m.nav.done();
    m.steer.xxa *= 0.98f, m.steer.zza *= 0.98f;  // applyInput
    if (UNLIKELY(dead_or_dying(t.row))) {        // isImmobile: what dies wants nothing
        m.steer.jumping = false;
        m.steer.xxa = 0.0f, m.steer.zza = 0.0f;
        return;
    }
    // Mob.isEffectiveAi: one whose tag says NoAI has its goals, and is not asked (nor moved: tick_living).
    if (UNLIKELY(no_ai(t.row))) return;
    ++m.no_action_time;
    // The two selectors, targets first: on the mob's even ticks - by its id - and on its first they look
    // (GoalSelector.tick), on the others only the goals that ask for every tick are ticked.
    const u64 tick_count = entity_tick_ - movers_[t.slot].born + 1;
    const bool looks = ((tick_count + static_cast<u64>(t.slot + 1)) & 1) == 0 || tick_count <= 1;
    const Layout& lay = layout();
    for (const u32 sel : {1u, 0u}) {
        const u32 first = sel ? t.type.targets : t.type.goals, count = sel ? t.type.target_count : t.type.goal_count;
        if (count == 0) continue;
        Host host{t, first};
        const std::span<const ai::SelectorRow> rows{lay.rows + first, count};
        if (looks)
            ai::selector_tick(m.running[sel], m.locked[sel], sel ? u8{0} : m.disabled, rows, host);
        else if (m.running[sel])
            ai::selector_tick_running(m.running[sel], rows, false, host);
    }
    ai::nav_tick(m, t.self, t.env);
    // (customServerAiStep: an Animal's is "if (getAge() != 0) inLove = 0" - asked where its love is: Game::in_love.)
    ai::move_control(m, t.self, world_);
    ai::look_control(m, t.self);
    ai::jump_control(m);
    // Who follows a path is listed: a block that changes asks them (paths_near).
    if (const bool has_path = !m.nav.done(); UNLIKELY(has_path != had_path)) {
        if (has_path) {
            m.walker = static_cast<u32>(walkers_.size());
            walkers_.push_back(t.slot);
        } else {
            walkers_[m.walker] = walkers_.back();
            mind_of_slot_[walkers_[m.walker]]->walker = m.walker;
            walkers_.pop_back();
            m.walker = ~0u;
        }
    }
}

// A mob at rest still thinks (docs/conventions/mob-ai.md, "At rest, with a mind"): its tick is the thought
// alone - the selectors, the controls, the body's rotation - and its body is as it was. True: the mind gave
// an input that moves, a jump, or another yRot, and the rest of this tick is the body's (tick_living).
bool Game::think_at_rest(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    ai::Mind& m = *mind_of_slot_[slot];
    const Mover& mv = movers_[slot];
    phys::Kind own;
    const phys::Kind* kind = &phys::living_kind(ents_.type[row]);
    if (UNLIKELY(mv.own_physics)) own = phys::living_kind(ents_.type[row], physics_values(slot)), kind = &own;
    if (const entity::Cold* cold = ents_.cold(row);
        UNLIKELY(cold != nullptr) && cold->age < 0 && entity_type::kInfo[ents_.type[row]].ageable) {
        if (kind != &own) own = *kind, kind = &own;
        const PoseSize size = size_of_ageable(row);
        own.width = size.width, own.height = size.height, own.eye_height = size.eyes;
    }
    ambient_sound(row, m);
    MobTick t{*this, slot, row, m, mobs::kMobs[mobs::kMobOf[ents_.type[row]]], self_of(slot, row, *kind), nav_env()};
    const float yaw = t.self.yaw;
    think(t);
    // (...or its class counts something down that is shown: that is its tick's, behind the move.)
    const bool wakes = m.steer.moves() || m.steer.jumping || m.steer.no_jump_delay != 0 || m.move_op != ai::kMoveWait ||
                       std::bit_cast<u32>(t.self.yaw) != std::bit_cast<u32>(yaw) || (m.bits & ai::kOwnStep);
    if (!wakes) ai::body_rotation(m, t.self, t.self.x, t.self.z);  // (it did not move)
    store_self(row, t.self);
    return wakes;
}

// Mob.baseTick: now and then it is heard - a draw in a thousand against a count that goes up from minus its
// class's interval ("random.nextInt(1000) < ambientSoundTime++").
void Game::ambient_sound(u32 row, ai::Mind& m) {
    if (UNLIKELY(dead_or_dying(row))) return;
    const i32 drawn = static_cast<i32>(random_int(1000));
    if (LIKELY(drawn >= m.ambient_sound_time++)) return;
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m.type]];
    m.ambient_sound_time = -static_cast<i32>(type.ambient_interval);  // resetAmbientSoundTime
    // getAmbientSound: its class's - or its sound variant's, a young one's where the variant has those.
    const mobs::SoundSet* set = sound_set(row);
    const u32 sound = set ? set->ambient : type.ambient_sound;
    if (sound != mobs::kNoSound) make_sound(row, sound);
}

// ---------------------------------------------------------------------------- who is near

// The players within two chunks of a chunk, and whether any is within eight: one walk over the players a
// chunk that asks in a tick, however many mobs of it ask.
Game::Near Game::players_near(i32 cx, i32 cz) {
    if (UNLIKELY(near_tick_ != tick_)) {
        near_tick_ = tick_;
        near_players_.clear();
        if (near_cells_.empty()) near_cells_.resize(kNearCells);
        // (EntitySelector.NO_SPECTATORS, of the players that are in the level: is there one at all?)
        near_anybody_ = false;
        for (u32 pi = 0; pi < players_.size() && !near_anybody_; ++pi)
            near_anybody_ = !players_[pi].spectator() && !(ents_.flags[pi] & entity::flag::kGone);
    }
    NearCell& cell =
        near_cells_[(static_cast<u32>(cx) * 0x9E3779B1u ^ static_cast<u32>(cz) * 0x85EBCA6Bu) >> 22 & (kNearCells - 1)];
    if (cell.tick != tick_ || cell.cx != cx || cell.cz != cz) {
        cell.cx = cx, cell.cz = cz, cell.tick = tick_;
        cell.first = static_cast<u32>(near_players_.size());
        cell.within8 = false;
        const u32 np = static_cast<u32>(players_.size());
        for (u32 pi = 0; pi < np; ++pi) {
            const i32 dx = std::abs(chunk_of(ents_.x[pi]) - cx), dz = std::abs(chunk_of(ents_.z[pi]) - cz);
            const i32 far = std::max(dx, dz);
            if (far <= 8) cell.within8 = true;
            if (far <= 2) near_players_.push_back(pi);
        }
        cell.count = static_cast<u16>(near_players_.size() - cell.first);
    }
    return {{near_players_.data() + cell.first, cell.count}, cell.within8};
}

// Mob.checkDespawn. False: it is gone. A mob nobody has been near for a while stops strolling (noActionTime),
// and one that is not to stay goes: at once beyond its category's despawn distance, and by one draw in 800 a
// tick after 600 ticks beyond the distance it is safe within.
bool Game::despawn_check(u32 slot, u32 row, ai::Mind& m) {
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m.type]];
    if (UNLIKELY(difficulty_ == Difficulty::kPeaceful && !type.peaceful)) {
        remove_entity(slot);
        return false;
    }
    const entity::Cold* cold = ents_.cold(row);
    const bool persistent = cold && (cold->bits & entity::cold::kPersistent);  // (requiresCustomPersistence: nothing rides)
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
    const bool may_go = !persistent && !type.stays;
    const double safe = static_cast<double>(type.no_despawn_distance * type.no_despawn_distance);
    if (UNLIKELY(may_go) && !(nearest < safe) && near.within8) {
        const u32 np = static_cast<u32>(players_.size());
        for (u32 pi = 0; pi < np; ++pi) look(pi);
    }
    if (UNLIKELY(may_go) && nearest > static_cast<double>(type.despawn_distance * type.despawn_distance)) {
        remove_entity(slot);
        return false;
    }
    if (!persistent && m.no_action_time > 600 && random_int(800) == 0 && nearest > safe && !type.stays) {
        remove_entity(slot);
        return false;
    }
    if (nearest < safe) m.no_action_time = 0;
    return true;
}

// ---------------------------------------------------------------------------- whom it may take, what a place is worth

// LivingEntity.getVisibilityPercent(targetingEntity): how much of the range it is seen over - four fifths of it
// sneaking, and invisible seven tenths of what of its armor it wears (a tenth, at the least).
double Game::visibility_percent(u32 target, u32) const {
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
    return std::clamp(percent, 0.0, 10.0);
}

// LivingEntity.hasLineOfSight(target): from eye to eye, no block's collision shape in the way, and not
// further than 128.
bool Game::has_line_of_sight(const MobTick& t, u32 target) {
    const double from[3] = {t.self.x, t.self.eye_y(), t.self.z};
    const double eye = target < players_.size()
                           ? eye_y(target)
                           : ents_.y[target] + static_cast<double>(entity_type::kInfo[ents_.type[target]].eye_height);
    const double to[3] = {ents_.x[target], eye, ents_.z[target]};
    const double dx = to[0] - from[0], dy = to[1] - from[1], dz = to[2] - from[2];
    if (std::sqrt(dx * dx + dy * dy + dz * dz) > 128.0) return false;
    return !world::clip(world_, from, to, world::ClipBlock::kCollider, world::ClipFluid::kNone).hit;
}

// TargetingConditions.test(level, targeter, target), behind its selector: not itself, somebody that can be
// seen at all (no spectator, alive), within the range times how visible it is - never under two blocks - and
// in sight. (Of what is no fight: forNonCombat - the goals that fight come with their mobs.)
bool Game::can_target(const MobTick& t, u32 target, const Targeting& how) {
    if (target == t.row) return false;
    if (target < players_.size() && (players_[target].spectator() || (ents_.flags[target] & entity::flag::kGone))) return false;
    if (!alive(target)) return false;  // canBeSeenByAnyone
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
    // (MushroomCow.getWalkTargetValue: mycelium, where another animal has grass.)
    const world::BlockState good = kind == mobs::kWalkValueMooshroom ? gen::block::kMycelium : gen::block::kGrassBlock;
    if (world::block_of(world_.block(pos.x, pos.y - 1, pos.z)) == world::block_of(good)) return 10.0f;
    // LevelReader.getLightLevelDependentMagicValue: "v = getMaxLocalRawBrightness(pos) / 15f; curved = v / (4 -
    // 3 * v); Mth.lerp(dimensionType().ambientLight(), curved, 1)" - the overworld's ambient light is nought.
    const float v = static_cast<float>(raw_brightness(pos)) / 15.0f;
    return v / (4.0f - 3.0f * v) - 0.5f;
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
        const Mover& mv = movers_[slot];
        const phys::Kind kind =
            mv.own_physics ? phys::living_kind(ents_.type[row], physics_values(slot)) : phys::living_kind(ents_.type[row]);
        const ai::Self self = self_of(slot, row, kind);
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
    if (value && subscription == sub::kGoalSelectors) {
        const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[mind.type]];
        cb::DebugGoal goals[32];
        for (u32 i = 0; i < type.goal_count; ++i) {
            const mobs::GoalRow& r = mobs::kRows[type.goals + i];
            goals[i] = {r.priority, (mind.running[0] >> i & 1) != 0, r.name};
        }
        const std::span<const cb::DebugGoal> list{goals, type.goal_count};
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
        const cb::DebugPath packed{p.reached,
                                   static_cast<i32>(p.next),
                                   p.target.x,
                                   p.target.y,
                                   p.target.z,
                                   all.subspan(path_at, open_at - path_at),
                                   all.subspan(open_at, closed_at - open_at),
                                   all.subspan(closed_at, targets_at - closed_at),
                                   all.subspan(targets_at),
                                   mind.nav.max_distance_to_waypoint};
        bytes.commit(packed.encode(bytes.reserve(packed.bound())));
    }
    send(pi, cb::DebugEntityValue{ents_.net_id(row), subscription, value, {bytes.data, bytes.len}});
}

// LevelDebugSynchronizers.tick, then ServerDebugSubscribers.tick: of every mind that somebody sees, what
// changed since it was last told goes to whoever sees it and has asked. One test a loop while nobody asks.
void Game::tell_minds() {
    namespace sub = gen::debug_subscription;
    constexpr u32 kTold = 1u << sub::kGoalSelectors | 1u << sub::kEntityPaths;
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
                if ((fresh >> sub::kEntityPaths & 1) && d.path != 0 && m->nav.path && m->nav.path->debug)
                    tell_mind(pi, row, *m, sub::kEntityPaths, true);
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
            if ((subscribed >> sub::kGoalSelectors & 1) && (!d.goals_told || d.goals != m->running[0])) {
                d.goals = m->running[0], d.goals_told = true;
                changed |= 1u << sub::kGoalSelectors;
            }
            bool has_path = false;
            if (subscribed >> sub::kEntityPaths & 1) {
                // Mob.registerDebugValues: "path != null && path.debugData() != null ? new DebugPathInfo(path.copy(),
                // getMaxDistanceToWaypoint()) : null" - and Path.equals: the same search, as far along.
                const ai::Path* p = m->nav.path;
                has_path = p && p->debug;
                const u64 id = has_path ? p->debug->id : 0;
                const u32 next = has_path ? p->next : 0;
                const float distance = has_path ? m->nav.max_distance_to_waypoint : 0.0f;
                if (id != d.path || next != d.path_next || distance != d.path_distance) {
                    d.path = id, d.path_next = next, d.path_distance = distance;
                    changed |= 1u << sub::kEntityPaths;
                }
            }
            if (LIKELY(!changed)) continue;
            for (u32 pi = 0; pi < np; ++pi) {
                const u32 told = players_[pi].debug_told & changed;
                if (!told || !tracker_.sees(pi, row)) continue;
                if (told >> sub::kGoalSelectors & 1) tell_mind(pi, row, *m, sub::kGoalSelectors, true);
                if (told >> sub::kEntityPaths & 1) tell_mind(pi, row, *m, sub::kEntityPaths, has_path);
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

}  // namespace server
