// SPDX-License-Identifier: GPL-3.0-or-later
// The fish (net.minecraft.world.entity.animal.fish, 26.3), as far as it is no table's:
//   AbstractFish            aiStep (it flops where it lies on land), requiresCustomPersistence, removeWhenFarAway, mobInteract,
//                           FishSwimGoal
//   AbstractSchoolingFish   who swims behind whom: tick, startFollowing, stopFollowing, addFollowers, finalizeSpawn;
//                           FollowFlockLeaderGoal
//   Salmon, TropicalFish    finalizeSpawn: its size; its colours, which a school has in common
//   Pufferfish              tick, aiStep, touch, playerTouch, PufferfishPuffGoal
// How they swim is docs/conventions/physics.md, "What swims"; what they show and save, how large one is and the bucket it goes
// into are entity/bucketed.hpp and server/items/mob_buckets.cpp. Left out: teams (doTeamsAllowDamage).
#include <algorithm>
#include <vector>

#include "ai/selector.hpp"
#include "entity/bucketed.hpp"
#include "server/mobs/class_hooks.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace dmg = proto::gen::damage;
namespace cold = entity::cold;

namespace {

// getFlopSound, of each.
u32 flop_sound(u32 type) {
    switch (type) {
        case entity_type::kSalmon: return gen::sound::kEntitySalmonFlop;
        case entity_type::kTropicalFish: return gen::sound::kEntityTropicalFishFlop;
        case entity_type::kPufferfish: return gen::sound::kEntityPufferFishFlop;
        case entity_type::kTadpole: return gen::sound::kEntityTadpoleFlop;
        default: return gen::sound::kEntityCodFlop;
    }
}

// getMaxSchoolSize: AbstractFish.getMaxSpawnClusterSize, and a salmon's own.
constexpr i32 max_school(u32 type) { return type == entity_type::kSalmon ? 5 : 8; }

}  // namespace

struct Fish;
template <>
struct ClassCode<Fish> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;
    static constexpr u32 kNone = entity::kNone;

    // Whoever is in a grid and touches `area`, by its row (Level.getEntitiesOfClass): in the order of the grids' cells, where
    // vanilla has that of its entity sections. `fn` makes and removes nobody.
    template <class Fn>
    static void each_near(const Game& g, const world::Aabb& area, Fn&& fn) {
        const double reach = static_cast<double>(std::max(g.push_half_width_, g.still_half_width_));
        const i32 x0 = Game::push_cell_of(area.min[0] - reach), z0 = Game::push_cell_of(area.min[2] - reach);
        const i32 x1 = Game::push_cell_of(area.max[0] + reach), z1 = Game::push_cell_of(area.max[2] + reach);
        const auto look = [&](u32 slot) {
            const u32 row = g.ents_.by_slot(slot);
            if (row != kNone && world::intersects(area, g.box_of(row)) && g.in_search(row, area)) fn(row);
        };
        g.push_grid_.for_each(x0, z0, x1, z1, look);
        g.still_grid_.for_each(x0, z0, x1, z1, look);
    }

    // ---------------------------------------------------------------------------- AbstractFish

    static bool from_bucket(const Game& g, u32 row) {
        const entity::Cold* c = g.ents_.cold(row);
        return c && c->from_bucket;
    }
    // removeWhenFarAway: "!fromBucket() && !hasCustomName()"
    static bool stays(const Game& g, u32 row, const ai::Mind&) {
        const entity::Cold* c = g.ents_.cold(row);
        return c && (c->from_bucket || !c->name.empty());
    }

    // aiStep, before the rest of it: "if (!isInWater() && onGround() && verticalCollision)" it jumps where it lies.
    static void flops(Game& g, u32 row, phys::Motion& m, phys::Body& b) {
        if (LIKELY(b.in_water || !b.on_ground || !b.vertical_collision)) return;
        const auto aside = [&] { return static_cast<double>((g.random_float() * 2.0f - 1.0f) * 0.05f); };
        m.vel[0] = m.vel[0] + aside();
        m.vel[1] = m.vel[1] + 0.4000000059604645;
        m.vel[2] = m.vel[2] + aside();
        b.on_ground = false;
        b.needs_sync = true;
        g.make_sound(row, flop_sound(g.ents_.type[row]));
    }

    // mobInteract: "Bucketable.bucketMobPickup(player, hand, this).orElse(super.mobInteract(player, hand))"
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const Game::Player& p = g.players_[pi];
        const ItemStack held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        used = g.take_into_bucket(pi, row, hand, held);
        return used != Game::Used::kPass;
    }

    // FishSwimGoal.canUse: "fish.canRandomSwim() && super.canUse()" - what goes in a school does while it follows nobody.
    static bool swim_can_use(T& t, const Row& row, void* state) {
        if (is_a(t.mind, mobs::kClassAbstractSchoolingFish) && follows(t.g, school(t.mind)) != kNone) return false;
        return Goals::random_swim_can_use(t, row, state);
    }

    // ---------------------------------------------------------------------------- AbstractSchoolingFish

    static SchoolOwn& school(ai::Mind& m) { return own<SchoolOwn>(m, mobs::kClassAbstractSchoolingFish); }
    // isFollower: "leader != null && leader.isAlive()" - the row of that one, or none.
    static u32 follows(const Game& g, const SchoolOwn& o) {
        if (LIKELY(o.leader == 0)) return kNone;
        const u32 leader = g.ents_.resolve(o.leader);
        return leader != kNone && g.alive(leader) ? leader : kNone;
    }
    // canBeFollowed: "hasFollowers() && schoolSize < getMaxSchoolSize()"
    static bool leads_with_room(const SchoolOwn& o, u32 type) { return o.more > 0 && o.more < max_school(type) - 1; }

    // startFollowing
    static void follow(Game& g, ai::Mind& m, u32 leader) {
        school(m).leader = g.ents_.handle(leader);
        if (ai::Mind* its = g.mind_of(g.ents_.slot[leader])) ++school(*its).more;
    }
    // stopFollowing: "leader.removeFollower(); leader = null"
    static void leave(Game& g, SchoolOwn& o) {
        const u32 leader = o.leader ? g.ents_.resolve(o.leader) : kNone;
        o.leader = 0;
        if (leader == kNone) return;  // (it is gone, and so is its count)
        if (ai::Mind* its = g.mind_of(g.ents_.slot[leader])) --school(*its).more;
    }

    // FollowFlockLeaderGoal.nextStartTick: "reducedTickDelay(200 + mob.getRandom().nextInt(200) % 20)"
    static i32 next_start(Game& g) { return ai::reduced_tick_delay(200 + static_cast<i32>(g.random_int(200) % 20)); }
    // (The goal's constructor draws the first.)
    static void made(Game& g, ai::Mind& m) { school(m).next_start = next_start(g); }

    // The fish of this one's class within eight blocks of its box.
    template <class Fn>
    static void each_of_its_kind(const Game& g, u32 row, Fn&& fn) {
        const u32 type = g.ents_.type[row];
        each_near(g, world::inflated(g.box_of(row), 8.0, 8.0, 8.0), [&](u32 other) {
            if (g.ents_.type[other] == type) fn(other);
        });
    }

    // tick, behind the rest of it: now and then who leads looks whether anybody is there, and with nobody of its kind about it
    // leads no more - however many still follow.
    static bool school_after(Game& g, u32, u32 row, ai::Mind& m) {
        SchoolOwn& o = school(m);
        if (LIKELY(o.more <= 0) || g.random_int(200) != 1) return false;
        u32 near = 0;
        each_of_its_kind(g, row, [&](u32) { ++near; });
        if (near <= 1) o.more = 0;
        return false;
    }

    // canUse: it follows already; or - every hundred looks or so, of one that nobody follows - it looks about for one of its kind
    // that leads and has room, and is that one's with everybody else there who follows nobody; without one they are its own.
    static bool flock_can_use(T& t, const Row&, void*) {
        Game& g = t.g;
        SchoolOwn& o = school(t.mind);
        if (o.more > 0) return false;  // hasFollowers
        if (follows(g, o) != kNone) return true;
        if (o.next_start > 0) {
            --o.next_start;
            return false;
        }
        o.next_start = next_start(g);
        const auto its = [&](u32 row) -> SchoolOwn* {
            ai::Mind* m = g.mind_of(g.ents_.slot[row]);
            return m ? &school(*m) : nullptr;
        };
        const u32 type = g.ents_.type[t.row];
        u32 leader = kNone;
        each_of_its_kind(g, t.row, [&](u32 other) {
            if (leader != kNone) return;
            if (const SchoolOwn* s = its(other); s && leads_with_room(*s, type)) leader = other;
        });
        if (leader == kNone) leader = t.row;
        // addFollowers: "stream.limit(getMaxSchoolSize() - schoolSize).filter(f -> f != this).forEach(f ->
        // f.startFollowing(this))", of those who follow nobody - itself among them, where it does: it takes a place of the limit,
        // and follows nobody.
        i32 room = max_school(type) - 1 - its(leader)->more;
        each_of_its_kind(g, t.row, [&](u32 other) {
            const SchoolOwn* s = its(other);
            if (room <= 0 || !s || follows(g, *s) != kNone) return;
            --room;
            if (other != leader) follow(g, *g.mind_of(g.ents_.slot[other]), leader);
        });
        return follows(g, o) != kNone;
    }
    // canContinueToUse: "isFollower() && inRangeOfLeader()", which is within eleven blocks.
    static bool flock_can_continue(T& t, const Row&, void*) {
        const u32 leader = follows(t.g, school(t.mind));
        if (leader == kNone) return false;
        const entity::Store& e = t.g.ents_;
        const double dx = t.self.x - e.x[leader], dy = t.self.y - e.y[leader], dz = t.self.z - e.z[leader];
        return dx * dx + dy * dy + dz * dz <= 121.0;
    }
    static void flock_start(T& t, const Row&, void*) { school(t.mind).recalc = 0; }
    static void flock_stop(T& t, const Row&, void*) { leave(t.g, school(t.mind)); }
    static void flock_tick(T& t, const Row& row, void*) {
        SchoolOwn& o = school(t.mind);
        if (--o.recalc > 0) return;
        o.recalc = ai::adjusted_tick_delay(10, (row.bits & mobs::kRowEveryTick) != 0);
        const u32 leader = follows(t.g, o);  // pathToLeader: "if (isFollower()) getNavigation().moveTo(leader, 1.0)"
        if (leader == kNone) return;
        const entity::Store& e = t.g.ents_;
        ai::nav_move_to_entity(t.way(), t.goer(), t.env, {floor_int(e.x[leader]), floor_int(e.y[leader]), floor_int(e.z[leader])},
                               1.0);
    }

    // finalizeSpawn, behind Mob's: the first of a group is whom the others follow (SchoolSpawnGroupData).
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        g.finalize_shared(slot, group, reason);
        const u32 row = g.ents_.by_slot(slot);
        ai::Mind* m = g.mind_of(slot);
        if (row == kNone || !m) return;
        if (group.kind == SpawnGroup::kNone) {
            group.kind = SpawnGroup::kSchool;
            group.leader = g.ents_.handle(row);
        } else if (const u32 leader = g.ents_.resolve(group.leader); leader != kNone) {
            follow(g, *m, leader);
        }
    }

    // Salmon.finalizeSpawn: how large it is, before the rest of it.
    static void finalize_salmon(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        g.set_figure(g.ents_.by_slot(slot), entity::salmon_drawn(g.random_int(95)));
        finalize(g, slot, group, reason);
    }

    // TropicalFish.finalizeSpawn, behind the school's: a school is of one kind, which its first one draws - nine times in ten one
    // of the common ones (TropicalFishGroupData). Else it is any there may be, and stays alone ("isSchool = false":
    // SpawnGroup::full).
    static void finalize_tropical(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        finalize(g, slot, group, reason);
        const u32 row = g.ents_.by_slot(slot);
        if (row == kNone) return;
        if (group.kind != SpawnGroup::kTropicalFish) {
            bool common = false;
            const i32 fish = entity::tropical_fish_drawn(
                [&] {
                    const float drawn = g.random_float();
                    common = static_cast<double>(drawn) < 0.9;
                    return drawn;
                },
                [&](u32 bound) { return g.random_int(bound); });
            if (!common) {
                group.full = true;
                return g.set_figure(row, fish);
            }
            group.kind = SpawnGroup::kTropicalFish;
            group.leader = g.ents_.handle(row);
            group.fish = fish;
        }
        g.set_figure(row, group.fish);
    }

    // ---------------------------------------------------------------------------- Pufferfish

    static PufferfishOwn& puffer(ai::Mind& m) { return own<PufferfishOwn>(m, mobs::kClassPufferfish); }

    // TARGETING_CONDITIONS' selector, SCARY_MOB: no creative player, and none of #not_scary_for_pufferfish.
    static bool scares(const Game& g, u32 row) {
        if (row < g.players_.size() && g.players_[row].instabuild()) return false;
        return !listed(mobs::fish::kNotScaryForPufferfish, g.ents_.type[row]);
    }

    // setPuffState: whoever sees it is shown it, and it is as large as it says - and is where that fits (onSyncedDataUpdated:
    // refreshDimensions).
    static void puff(Game& g, u32 row, i32 state, u32 sound) {
        g.make_sound(row, sound);
        const u32 slot = g.ents_.slot[row];
        const PoseSize before = g.size_of(row);
        g.set_figure(row, state);
        const PoseSize now = g.size_of(row);
        if ((now.width > before.width || now.height > before.height) && !g.movers_[slot].body.first_tick) g.grown(row, before);
        g.wake(slot);
    }

    // tick, before the rest of it: while somebody scares it it is blown up - half at once, all of it forty ticks later -, and
    // once nobody does it lets the air out again, sixty ticks later and forty behind that.
    static bool puffer_before(Game& g, u32, u32& row, ai::Mind& m) {
        PufferfishOwn& o = puffer(m);
        if (LIKELY(o.inflate <= 0) && LIKELY(g.figure(row) == 0)) return true;
        if (!g.alive(row) || g.no_ai(row)) return true;
        const i32 is = g.figure(row);
        if (o.inflate > 0) {
            if (is == 0)
                puff(g, row, 1, gen::sound::kEntityPufferFishBlowUp);
            else if (o.inflate > 40 && is == 1)
                puff(g, row, 2, gen::sound::kEntityPufferFishBlowUp);
            o.inflate = java_add(o.inflate, 1);
        } else {
            if (o.deflate > 60 && is == 2)
                puff(g, row, 1, gen::sound::kEntityPufferFishBlowOut);
            else if (o.deflate > 100 && is == 1)
                puff(g, row, 0, gen::sound::kEntityPufferFishBlowOut);
            o.deflate = java_add(o.deflate, 1);
        }
        return true;
    }

    // getDefaultDimensions: "super.getDefaultDimensions(pose).scale(getScale(getPuffState()))" - as large as any that is so by
    // what it is one of (sized_by_figure). A hook, for its tick changes it: what has one is sized again behind `before`.
    static PoseSize puffer_size(const Game& g, u32 row) { return g.size_by_age(row); }

    static entity::DamageSource sting(u32 slot) {  // "damageSources().mobAttack(this)"
        entity::DamageSource source = entity::damage_of(dmg::kMobAttack);
        source.cause = source.direct = slot;
        return source;
    }
    // "new MobEffectInstance(MobEffects.POISON, 60 * puffState, 0)": puffState is one or two.
    static entity::Effect poison(i32 puffed) { return {60 * puffed, static_cast<u8>(gen::effect::kPoison), 0}; }

    // aiStep, behind the rest of it: blown up it stings every mob that touches it, or nearly.
    static bool puffer_after(Game& g, u32 slot, u32 row, ai::Mind&) {
        const i32 puffed = g.figure(row);
        if (LIKELY(puffed <= 0) || !g.alive(row)) return false;
        std::vector<entity::Handle> near;  // (a hit may make entities, and rows move; it holds nothing where nobody touches it)
        each_near(g, world::inflated(g.box_of(row), 0.3, 0.3, 0.3), [&](u32 other) {
            if (other != row && entity_type::kInfo[g.ents_.type[other]].mob && g.can_be_seen(other) && scares(g, other))
                near.push_back(g.ents_.handle(other));
        });
        const entity::Handle self = g.ents_.handle(row);
        for (const entity::Handle who : near) {
            u32 other = g.ents_.resolve(who);
            if (other == kNone || !g.alive(other)) continue;
            if (!g.hurt(other, sting(slot), static_cast<float>(1 + puffed))) continue;
            row = g.ents_.resolve(self);
            if ((other = g.ents_.resolve(who)) != kNone) g.add_effect(other, poison(puffed), row != kNone ? slot : kNone);
            if (row == kNone) return false;
            g.mob_play_sound(row, gen::sound::kEntityPufferFishSting, 1.0f, 1.0f);
        }
        return false;
    }

    // playerTouch: ...and so a player, whose client is told (it hears the sting by that).
    static void touched(Game& g, u32 row, u32 pi) {
        const i32 puffed = g.figure(row);
        if (puffed <= 0) return;
        const u32 slot = g.ents_.slot[row];
        const entity::Handle self = g.ents_.handle(row);
        const entity::Cold* c = g.ents_.cold(row);
        const bool silent = c && (c->bits & cold::kSilent);
        if (!g.hurt(pi, sting(slot), static_cast<float>(1 + puffed))) return;
        if (!silent) g.send(pi, cb::GameEvent{cb::GameEvent::kPufferFishSting, 0.0f});
        g.add_effect(pi, poison(puffed), g.ents_.resolve(self) != kNone ? slot : kNone);
    }

    // PufferfishPuffGoal.canUse: whether anybody that lives is within two blocks of its box who scares it - seen or not, in sight
    // or not (forNonCombat().ignoreInvisibilityTesting().ignoreLineOfSight()).
    static bool puff_can_use(T& t, const Row&, void*) {
        const Game& g = t.g;
        bool some = false;
        each_near(g, world::inflated(g.box_of(t.row), 2.0, 2.0, 2.0), [&](u32 other) {
            some = some || (other != t.row && g.living(other) && g.can_be_seen(other) && scares(g, other));
        });
        return some;
    }
    static void puff_start(T& t, const Row&, void*) {
        PufferfishOwn& o = puffer(t.mind);
        o.inflate = 1, o.deflate = 0;
    }
    static void puff_stop(T& t, const Row&, void*) { puffer(t.mind).inflate = 0; }
};
using Code = ClassCode<Fish>;

constinit const ClassHooks kHooksAbstractFish = {
    .acts = Code::flops,
    .stays = Code::stays,
    .persists = Code::from_bucket,  // requiresCustomPersistence: "super.requiresCustomPersistence() || fromBucket()"
    .interact = Code::interact,
};
constinit const ClassHooks kHooksAbstractSchoolingFish = {
    .after = Code::school_after,
    .made = Code::made,
    .finalize = Code::finalize,
};
constinit const ClassHooks kHooksSalmon = {.finalize = Code::finalize_salmon};
constinit const ClassHooks kHooksTropicalFish = {.finalize = Code::finalize_tropical};
constinit const ClassHooks kHooksPufferfish = {
    .before = Code::puffer_before,
    .after = Code::puffer_after,
    .touched = Code::touched,
    .size = Code::puffer_size,
};

constinit const GoalOps kGoalOpsFishSwim = {.can_use = Code::swim_can_use,
                                            .can_continue = Goals::stroll_can_continue,
                                            .start = Goals::stroll_start,
                                            .stop = Goals::stroll_stop,
                                            .state_size = sizeof(StrollState)};
constinit const GoalOps kGoalOpsFollowFlockLeader = {.can_use = Code::flock_can_use,
                                                     .can_continue = Code::flock_can_continue,
                                                     .start = Code::flock_start,
                                                     .stop = Code::flock_stop,
                                                     .tick = Code::flock_tick};
constinit const GoalOps kGoalOpsPufferfishPuff = {
    .can_use = Code::puff_can_use, .start = Code::puff_start, .stop = Code::puff_stop};

}  // namespace server
