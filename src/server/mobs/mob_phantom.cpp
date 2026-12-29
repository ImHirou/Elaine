// SPDX-License-Identifier: GPL-3.0-or-later
// The phantom (net.minecraft.world.entity.monster.Phantom, 26.3): it circles over a place, and now and then comes down on
// somebody who is out under the sky. What is its class's own, behind its hooks (docs/conventions/mob-ai.md, "A class's hooks"):
//   its controls (PhantomMoveControl, PhantomLookControl, PhantomBodyRotationControl) and its four goals
//   (PhantomAttackStrategyGoal, PhantomSweepAttackGoal, PhantomCircleAroundAnchorGoal, PhantomAttackPlayerTargetGoal); its size,
//   and what goes by that (setPhantomSize, updatePhantomSizeInfo, getDefaultDimensions); finalizeSpawn, add /
//   readAdditionalSaveData.
// The arithmetic of how it flies is server/mobs/phantoms.hpp; how what flies is moved, and that its wings are told of, physics
// (docs/conventions/physics.md, "What flies"); that the sun burns it, Mob's (Game::burn_undead: #burn_in_daylight); what brings
// it, server/mobs/spawner_phantoms.cpp.
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/phantoms.hpp"

#include "entity/variants.hpp"
#include "nbt/nbt.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr u32 kLevelEventPhantomBite = 1039;  // LevelEvent.SOUND_PHANTOM_BITE
constexpr unsigned short kCats[] = {entity_type::kCat};

// None of its goals asks for every tick: Goal.adjustedTickDelay(ticks).
constexpr i32 delay(i32 ticks) { return ai::adjusted_tick_delay(ticks, false); }

struct StrategyState {  // PhantomAttackStrategyGoal
    i32 next_sweep;     // nextSweepTick
};
struct SweepState {  // PhantomSweepAttackGoal
    i32 cat_search;  // catSearchTick: the tick of its own from which on it looks for cats again
    bool scared;     // isScaredOfCat
};

}  // namespace

struct Phantom;
template <>
struct ClassCode<Phantom> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static PhantomOwn& own_of(ai::Mind& m) { return own<PhantomOwn>(m, mobs::kClassPhantom); }
    static bool silent(const Game& g, u32 row) {
        const entity::Cold* c = g.ents_.cold(row);
        return c && (c->bits & entity::cold::kSilent);
    }

    // ---- how large it is
    static i32 size_of(const Game& g, u32 row) { return static_cast<i32>(g.ents_.shown(row, ed::phantom::kIdSize)); }

    // setPhantomSize, and what follows a size that is another (onSyncedDataUpdated -> updatePhantomSizeInfo):
    // "refreshDimensions(); getAttribute(ATTACK_DAMAGE).setBaseValue((double)(6 + getPhantomSize()))". So one of size nought -
    // which is how every one begins, and what those that come by themselves stay - hits by the two points that any monster is
    // made with, not by six. (Both places that set a size do it before its first tick: Entity.refreshDimensions moves nobody
    // then.)
    static void set_size(Game& g, u32 row, i32 size) {
        const i32 now = std::clamp(size, 0, phantoms::kMaxSize);
        if (!g.ents_.set_shown(row, ed::phantom::kIdSize, now)) return;
        g.grew_wider(row);
        g.change_attribute(row, attr::kAttackDamage, [now](entity::Attributes& at, u32 slot) {
            at.set_base(slot, attr::kAttackDamage, static_cast<double>(6 + now));
        });
    }
    static float scale(const Game& g, u32 row) { return phantoms::scale_of(size_of(g, row)); }
    static PoseSize sized(i32 size) {
        const entity_type::Info& info = entity_type::kInfo[entity_type::kPhantom];
        const float by = phantoms::scale_of(size);
        return {info.width * by, info.height * by, info.eye_height * by};
    }
    static PoseSize size(const Game& g, u32 row) { return sized(size_of(g, row)); }
    static PoseSize size_to_be(u32, const nbt::Tag& tag) {
        return sized(std::clamp(int_or(tag, "size", 0), 0, phantoms::kMaxSize));
    }

    // ---- how it is made, and what is kept of it
    static void made(Game&, ai::Mind& m) {
        PhantomOwn& o = own_of(m);
        o.speed = 0.1f;
        o.next_scan = ai::reduced_tick_delay(20);
    }
    // "anchorPoint = blockPosition().above(5); setPhantomSize(0); return super.finalizeSpawn(..)"
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        if (ai::Mind* const m = g.mind_of(slot); m != nullptr && row != kNone) {
            PhantomOwn& o = own_of(*m);
            o.anchor = block_position(g.ents_, row);
            o.anchor.y += 5;
            o.has_anchor = true;
            set_size(g, row, 0);
        }
        g.finalize_shared(slot, group, reason);
    }
    // "anchorPoint = input.read("anchor_pos", BlockPos.CODEC).orElse(null); setPhantomSize(input.getIntOr("size", 0))"
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        PhantomOwn& o = own_of(m);
        i32 at[3] = {0, 0, 0};
        o.has_anchor = three_ints(tag.get("anchor_pos"), at);
        o.anchor = {at[0], at[1], at[2]};
        set_size(g, row, int_or(tag, "size", 0));
    }
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
        const PhantomOwn& o = own<PhantomOwn>(m, mobs::kClassPhantom);
        if (o.has_anchor) w.put_int_array("anchor_pos", std::array<i32, 3>{o.anchor.x, o.anchor.y, o.anchor.z});
        if (const i32 size = size_of(g, row); all || size != 0) w.put_int("size", size);
    }

    // ---- its controls
    // PhantomMoveControl.tick, in the place of MoveControl's: nothing gives it an input to walk by, its velocity is all there is.
    static void move_control(T& t) {
        Game& g = t.g;
        PhantomOwn& o = own_of(t.mind);
        const u32 row = t.row;
        phantoms::Flight f{{t.self.x, t.self.y, t.self.z},
                           {g.ents_.vx[row], g.ents_.vy[row], g.ents_.vz[row]},
                           t.self.yaw,
                           t.self.pitch,
                           o.speed};
        const bool flew = phantoms::steer(f, o.target, g.movers_[t.slot].body.horizontal_collision);
        o.speed = f.speed;
        t.self.yaw = f.yaw;
        if (!flew) return;
        t.self.pitch = f.pitch;
        t.mind.body_yaw = f.yaw;  // "yBodyRot = getYRot()"
        g.ents_.vx[row] = f.vel[0], g.ents_.vy[row] = f.vel[1], g.ents_.vz[row] = f.vel[2];
    }
    // PhantomLookControl.tick does nothing: it looks where it goes, up and down as well.
    static void look_control(T&) {}
    // PhantomBodyRotationControl.clientTick: "yHeadRot = yBodyRot; yBodyRot = getYRot()"
    static bool turn_body(Game&, u32, ai::Mind& m, ai::Self& self, double, double) {
        self.head_yaw = m.body_yaw;
        m.body_yaw = self.yaw;
        return true;
    }

    // ---- whom it is after
    // "target != null ? canAttack(level, target, TargetingConditions.DEFAULT) : false": one it may attack and sees, however far.
    static bool sees_target(T& t) {
        const u32 target = t.g.target_of(t.row, t.mind);
        return target != kNone && t.g.can_target(t, target, {.combat = true, .line_of_sight = false}) && t.g.sees(t, target);
    }

    // PhantomAttackPlayerTargetGoal.canUse: once in three seconds it takes the highest of the players it may attack and sees
    // within sixteen blocks around it and sixty-four up and down ("players.sort(Comparator.comparing(Entity::getY).reversed())":
    // of two as high the first of the level's). Whoever attackTargeting takes (getNearbyPlayers: within 64, by how well it is
    // seen) TargetingConditions.DEFAULT takes too, so the first of them is the one.
    static bool scan_can_use(T& t, const Row&, void*) {
        PhantomOwn& o = own_of(t.mind);
        if (o.next_scan > 0) {
            --o.next_scan;
            return false;
        }
        o.next_scan = ai::reduced_tick_delay(60);
        Game& g = t.g;
        const world::Aabb area =
            world::inflated(world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height), 16.0, 64.0, 16.0);
        u32 highest = kNone;
        for (u32 pi = 0; pi < static_cast<u32>(g.players_.size()); ++pi) {
            const double at[3] = {g.ents_.x[pi], g.ents_.y[pi], g.ents_.z[pi]};
            bool in = highest == kNone || at[1] > g.ents_.y[highest];
            for (u32 a = 0; a < 3; ++a) in = in && at[a] >= area.min[a] && at[a] < area.max[a];  // AABB.contains
            if (in && g.can_target(t, pi, {.range = 64.0, .combat = true})) highest = pi;
        }
        if (highest == kNone) return false;
        g.set_target(t.row, t.mind, highest);
        return true;
    }
    static bool scan_can_continue(T& t, const Row&, void*) { return sees_target(t); }

    // ---- when it comes down
    // PhantomAttackStrategyGoal.setAnchorAboveTarget: twenty to thirty-nine blocks over whom it is after, and over the sea.
    static void anchor_above_target(T& t) {
        PhantomOwn& o = own_of(t.mind);
        if (!o.has_anchor) return;
        const u32 target = t.g.target_of(t.row, t.mind);
        if (target == kNone) return;  // (its goal is asked first whether there is one)
        BlockPos at = block_position(t.g.ents_, target);
        at.y += 20 + static_cast<i32>(t.next_int(20));
        if (at.y < t.g.sea_level_) at.y = t.g.sea_level_ + 1;
        o.anchor = at;
    }
    static bool strategy_can_use(T& t, const Row&, void*) { return sees_target(t); }
    static void strategy_start(T& t, const Row&, void* state) {
        static_cast<StrategyState*>(state)->next_sweep = delay(10);
        own_of(t.mind).swoops = false;
        anchor_above_target(t);
    }
    // "if (anchorPoint != null) anchorPoint = level().getHeightmapPos(MOTION_BLOCKING, anchorPoint).above(10 +
    // random.nextInt(20))"
    // - Level.getHeight: of a place beyond the world's border one over the sea, of a chunk that is not here the bottom of the
    // world.
    static void strategy_stop(T& t, const Row&, void*) {
        PhantomOwn& o = own_of(t.mind);
        if (!o.has_anchor) return;
        const Game& g = t.g;
        constexpr i32 kEdge = 30000000;
        const BlockPos at = o.anchor;
        i32 top = g.world_.min_y();
        if (at.x < -kEdge || at.z < -kEdge || at.x >= kEdge || at.z >= kEdge)
            top = g.sea_level_ + 1;
        else if (const world::Chunk* c = g.world_.find(at.x >> 4, at.z >> 4))
            top += static_cast<i32>(c->motion_blocking_at((static_cast<u32>(at.x) & 15) | (static_cast<u32>(at.z) & 15) << 4));
        o.anchor.y = top + 10 + static_cast<i32>(t.next_int(20));
    }
    // Eight to eleven seconds of circling, and it swoops - which is heard a long way off ("playSound(PHANTOM_SWOOP, 10.0f, 0.95f
    // + random.nextFloat() * 0.1f)").
    static void strategy_tick(T& t, const Row&, void* state) {
        PhantomOwn& o = own_of(t.mind);
        StrategyState& s = *static_cast<StrategyState*>(state);
        if (o.swoops || --s.next_sweep > 0) return;
        o.swoops = true;
        anchor_above_target(t);
        s.next_sweep = delay((8 + static_cast<i32>(t.next_int(4))) * 20);
        const float pitch = 0.95f + t.next_float() * 0.1f;
        if (!silent(t.g, t.row))
            t.g.play_sound(gen::sound::kEntityPhantomSwoop, gp::kEntity[entity_type::kPhantom].sound_source, t.self.x, t.self.y,
                           t.self.z, 10.0f, pitch);
    }

    // ---- how it comes down
    // "level().getEntitiesOfClass(Cat.class, getBoundingBox().inflate(16.0), EntitySelector.ENTITY_STILL_ALIVE)", and
    // "cat.hiss()" of each (makeSound of its sound variant's). True: there is one.
    static bool cats_hiss(T& t) {
        Game& g = t.g;
        if (LIKELY(g.count_of_types(kCats) == 0)) return false;
        const world::Aabb area =
            world::inflated(world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height), 16.0, 16.0, 16.0);
        bool any = false;
        const auto look = [&](u32 slot) {
            const u32 cat = g.ents_.by_slot(slot);
            if (cat == kNone || g.ents_.type[cat] != entity_type::kCat || !world::intersects(area, g.box_of(cat)) ||
                !g.alive(cat))
                return;
            any = true;
            const entity::Cold* c = g.ents_.cold(cat);
            const u32 variant = c && c->sound ? c->sound - 1u : entity::variants_of(entity_type::kCat).sound_standard;
            const bool young = c && g.is_small(cat, *c);
            g.make_sound(cat, mobs::cats::kSounds[std::min<usize>(variant, std::size(mobs::cats::kSounds) - 1)][young].hiss);
        };
        const double reach = static_cast<double>(std::max(g.push_half_width_, g.still_half_width_));
        const i32 x0 = g.push_cell_of(area.min[0] - reach), z0 = g.push_cell_of(area.min[2] - reach);
        const i32 x1 = g.push_cell_of(area.max[0] + reach), z1 = g.push_cell_of(area.max[2] + reach);
        g.push_grid_.for_each(x0, z0, x1, z1, look);
        g.still_grid_.for_each(x0, z0, x1, z1, look);
        return any;
    }
    static bool sweep_can_use(T& t, const Row&, void*) { return own_of(t.mind).swoops && t.g.target_of(t.row, t.mind) != kNone; }
    // canContinueToUse: somebody who lives, watches nobody and is not given everything - all three of which getTarget() asks by
    // itself -, and no cat near it, which is looked for once a second. ("if (tickCount > catSearchTick) { catSearchTick =
    // tickCount
    // + 20; ... }": what it found holds until it looks again, in its next swoop too.)
    static bool sweep_can_continue(T& t, const Row& row, void* state) {
        if (!sweep_can_use(t, row, state)) return false;
        SweepState& s = *static_cast<SweepState*>(state);
        if (const i32 ticks = static_cast<i32>(t.g.tick_count_in_turn(t.slot)); ticks > s.cat_search) {
            s.cat_search = java_add(ticks, 20);
            s.scared = cats_hiss(t);
        }
        return !s.scared;
    }
    static void sweep_stop(T& t, const Row&, void*) {
        t.g.set_target(t.row, t.mind, kNone);
        own_of(t.mind).swoops = false;
    }
    // At the middle of whom it is after, until it is a fifth of a block from them: it bites, and is up again. And so it is where
    // it ran into something, or was hit.
    static void sweep_tick(T& t, const Row&, void*) {
        Game& g = t.g;
        PhantomOwn& o = own_of(t.mind);
        const u32 target = g.target_of(t.row, t.mind);
        if (target == kNone) return;
        o.target[0] = g.ents_.x[target];
        o.target[1] = g.ents_.y[target] + static_cast<double>(g.size_of(target).height) * 0.5;
        o.target[2] = g.ents_.z[target];
        constexpr double kReach = 0.20000000298023224;
        const world::Aabb box =
            world::inflated(world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height), kReach, kReach, kReach);
        if (world::intersects(box, g.box_of(target))) {
            o.swoops = false;
            if (!g.sees(t, target)) return;  // "if (hasLineOfSight(target))": not through a wall it is beside
            const BlockPos at = block_position(g.ents_, t.row);
            g.mob_attack(t, target);
            if (t.row == kNone) return;
            if (!silent(g, t.row)) g.level_event(kLevelEventPhantomBite, at, 0);
        } else if (g.movers_[t.slot].body.horizontal_collision || g.vitals_of(t.row).hurt_time > 1) {
            // (wasHurtRecently, "hurtTime > 0": LivingEntity.baseTick has counted this tick off by then, and here that comes
            // behind.)
            o.swoops = false;
        }
    }

    // ---- how it circles
    static void next_on(T& t, phantoms::Circle& c) {
        PhantomOwn& o = own_of(t.mind);
        if (!o.has_anchor) o.anchor = block_position(t.g.ents_, t.row), o.has_anchor = true;
        phantoms::next_on(c, o.anchor, o.target);
    }
    static bool circle_can_use(T& t, const Row&, void*) {
        return !own_of(t.mind).swoops || t.g.target_of(t.row, t.mind) == kNone;
    }
    static void circle_start(T& t, const Row&, void* state) {
        phantoms::Circle& c = *static_cast<phantoms::Circle*>(state);
        c.distance = 5.0f + t.next_float() * 10.0f;
        c.height = -4.0f + t.next_float() * 9.0f;
        c.clockwise = t.g.random() >> 63 ? 1.0f : -1.0f;  // "random.nextBoolean() ? 1 : -1"
        next_on(t, c);
    }
    static void circle_tick(T& t, const Row&, void* state) {
        phantoms::Circle& c = *static_cast<phantoms::Circle*>(state);
        const PhantomOwn& o = own_of(t.mind);
        if (t.next_int(static_cast<u32>(delay(350))) == 0) c.height = -4.0f + t.next_float() * 9.0f;
        if (t.next_int(static_cast<u32>(delay(250))) == 0) {
            c.distance = c.distance + 1.0f;
            if (c.distance > 15.0f) c.distance = 5.0f, c.clockwise = -c.clockwise;
        }
        if (t.next_int(static_cast<u32>(delay(450))) == 0) {
            c.angle = t.next_float() * 2.0f * 3.1415927f;
            next_on(t, c);
        }
        // PhantomMoveTargetGoal.touchingTarget: "moveTargetPoint.distanceToSqr(getX(), getY(), getZ()) < 4.0"
        const double dx = o.target[0] - t.self.x, dy = o.target[1] - t.self.y, dz = o.target[2] - t.self.z;
        if (dx * dx + dy * dy + dz * dz < 4.0) next_on(t, c);
        // On its way down into a block it goes no lower than a block over what it circles about less four, on its way up no
        // higher than one under.
        const BlockPos at = block_position(t.g.ents_, t.row);
        if (o.target[1] < t.self.y && !world::is_air(t.g.world_.block(at.x, at.y - 1, at.z))) {
            c.height = std::max(1.0f, c.height);
            next_on(t, c);
        }
        if (o.target[1] > t.self.y && !world::is_air(t.g.world_.block(at.x, at.y + 1, at.z))) {
            c.height = std::min(-1.0f, c.height);
            next_on(t, c);
        }
    }
};

constinit const ClassHooks kHooksPhantom = {.move_control = ClassCode<Phantom>::move_control,
                                            .look_control = ClassCode<Phantom>::look_control,
                                            .turn_body = ClassCode<Phantom>::turn_body,
                                            .made = ClassCode<Phantom>::made,
                                            .finalize = ClassCode<Phantom>::finalize,
                                            .size = ClassCode<Phantom>::size,
                                            .size_to_be = ClassCode<Phantom>::size_to_be,
                                            .scale = ClassCode<Phantom>::scale,
                                            .loaded = ClassCode<Phantom>::loaded,
                                            .write = ClassCode<Phantom>::write};

constinit const GoalOps kGoalOpsPhantomAttackStrategy = {.can_use = ClassCode<Phantom>::strategy_can_use,
                                                         .start = ClassCode<Phantom>::strategy_start,
                                                         .stop = ClassCode<Phantom>::strategy_stop,
                                                         .tick = ClassCode<Phantom>::strategy_tick,
                                                         .state_size = sizeof(StrategyState)};
constinit const GoalOps kGoalOpsPhantomSweepAttack = {.can_use = ClassCode<Phantom>::sweep_can_use,
                                                      .can_continue = ClassCode<Phantom>::sweep_can_continue,
                                                      .stop = ClassCode<Phantom>::sweep_stop,
                                                      .tick = ClassCode<Phantom>::sweep_tick,
                                                      .state_size = sizeof(SweepState)};
constinit const GoalOps kGoalOpsPhantomCircleAroundAnchor = {.can_use = ClassCode<Phantom>::circle_can_use,
                                                             .start = ClassCode<Phantom>::circle_start,
                                                             .tick = ClassCode<Phantom>::circle_tick,
                                                             .state_size = sizeof(phantoms::Circle)};
constinit const GoalOps kGoalOpsPhantomAttackPlayerTarget = {.can_use = ClassCode<Phantom>::scan_can_use,
                                                             .can_continue = ClassCode<Phantom>::scan_can_continue};

}  // namespace server
