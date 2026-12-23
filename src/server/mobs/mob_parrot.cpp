// SPDX-License-Identifier: GPL-3.0-or-later
// A parrot (docs/conventions/mob-ai.md, "A class's hooks"; docs/conventions/taming.md): it flies from tree to tree and after
// whatever other mob is about, says what the monsters near it say, is tamed by seeds and killed by a cookie, and sits down on
// the shoulder of whom it belongs to.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Parrot (finalizeSpawn, aiStep, imitateNearbyMobs, getAmbient, mobInteract, hurtServer, canMate, getBreedOffspring,
//     canFlyToOwner, applyImplicitComponent, add / readAdditionalSaveData), Parrot.Variant, Parrot.ParrotWanderGoal,
//   ShoulderRidingEntity, LandOnOwnersShoulderGoal, FollowMobGoal
// How it flies is every flier's: flying.cpp, phys::Kind (docs/conventions/physics.md, "What flies"). Who sits on a player and
// what becomes of it there: shoulders.cpp.
//
// What is NOT here:
//   * its dance (partyParrot, setRecordPlayingNearby): a client's alone - LevelRenderer tells it of a jukebox, and nothing on a
//     server does.
#include "server/mobs/class_hooks.hpp"

#include "ai/control.hpp"
#include "ai/random_pos.hpp"
#include "nbt/nbt.hpp"
#include "server/save/tag_values.hpp"
#include "world/block.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kVariants = 5;                           // Parrot.Variant.values()
constexpr float kPrefersNoTree = 0.001f;               // WaterAvoidingRandomStrollGoal.PROBABILITY
constexpr double kSlowToSit = 100;                     // ShoulderRidingEntity.RIDE_COOLDOWN
constexpr i32 kPoisoned = 900;                         // of a cookie: "new MobEffectInstance(MobEffects.POISON, 900)"
constexpr float kMostDamage = 3.4028234663852886e38f;  // Float.MAX_VALUE

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

struct FollowMobState {
    u64 following;       // followingMob: an entity handle, 0: none
    double at[4];        // ...where it is, and how high its eyes are - or were, of one that has left
    i32 time_to_recalc;  // timeToRecalcPath
};

double distance_sqr(const ai::Self& self, const double at[3]) {
    const double dx = self.x - at[0], dy = self.y - at[1], dz = self.z - at[2];
    return dx * dx + dy * dy + dz * dz;
}

}  // namespace

// getAmbient(level, random): "if (level.getDifficulty() != Difficulty.PEACEFUL && random.nextInt(1000) == 0)", any of those it
// can do, with none of them about; else its own.
u32 Game::parrot_says() {
    if (difficulty_ == Difficulty::kPeaceful || random_int(1000) != 0) return gen::sound::kEntityParrotAmbient;
    return mobs::parrot::kImitates[mobs::parrot::kImitated[random_int(static_cast<u32>(std::size(mobs::parrot::kImitated)))]];
}

// imitateNearbyMobs(level, entity) - a parrot, or the player it sits on: one time in two it does one of the monsters within
// twenty blocks, as whoever says it is heard. True: it did.
bool Game::imitate_nearby(u32 row) {
    const entity::Cold* cold = ents_.cold(row);
    if (!alive(row) || (cold && (cold->bits & entity::cold::kSilent)) || random_int(2) != 0) return false;
    const world::Aabb area = world::inflated(box_of(row), 20.0, 20.0, 20.0);
    std::vector<u32>& about = imitated_;
    about.clear();
    const auto look = [&](u32 slot) {
        const u32 other = ents_.by_slot(slot);
        if (other == kNone || mobs::parrot::kImitates[ents_.type[other]] == mobs::parrot::kNoImitation) return;
        if (world::intersects(area, box_of(other)) && in_search(other, area)) about.push_back(other);
    };
    const double reach = static_cast<double>(std::max(push_half_width_, still_half_width_));
    const i32 x0 = push_cell_of(area.min[0] - reach), z0 = push_cell_of(area.min[2] - reach);
    const i32 x1 = push_cell_of(area.max[0] + reach), z1 = push_cell_of(area.max[2] + reach);
    push_grid_.for_each(x0, z0, x1, z1, look);
    still_grid_.for_each(x0, z0, x1, z1, look);
    if (about.empty()) return false;
    const u32 mob = about[random_int(static_cast<u32>(about.size()))];
    if (const entity::Cold* its = ents_.cold(mob); its && (its->bits & entity::cold::kSilent)) return false;
    const float up = random_float(), down = random_float();
    play_sound(mobs::parrot::kImitates[ents_.type[mob]], sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], 0.7f,
               (up - down) * 0.2f + 1.0f);
    return true;
}

struct Parrot;
template <>
struct ClassCode<Parrot> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static bool landed(const Game& g, u32 row) {
        const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        return m && own<ParrotOwn>(*m, mobs::kClassParrot).landed;
    }

    // ---- its tick

    // aiStep, ahead of super's: "if (level().getRandom().nextInt(400) == 0) imitateNearbyMobs(level(), this)" - ahead of its base
    // tick here, which changes nothing of it: one at rest has no other (ClassHooks::acts), and is heard as well.
    static bool before(Game& g, u32, u32& row, ai::Mind&) {
        if (UNLIKELY(g.random_int(400) == 0)) g.imitate_nearby(row);
        return true;
    }

    // It has sat down on a shoulder: what is left of its tick is over, and it is no entity any more.
    static bool after(Game& g, u32 slot, u32, ai::Mind& m) {
        if (UNLIKELY(own<ParrotOwn>(m, mobs::kClassParrot).landed)) g.remove_entity(slot);
        return false;
    }

    static u32 ambient(Game& g, u32, const ai::Mind&, u32) { return g.parrot_says(); }

    // hurtServer: "if (isInvulnerableTo(level, source)) return false; setOrderedToSit(false); return super.hurtServer(...)" -
    // what hurts it has it up.
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        if (UNLIKELY(landed(g, row)) || g.invulnerable_to_base(row, source) || g.immune_to(row, source)) return false;
        g.tell_to_sit(row, false);
        return g.hurt_living(row, source, damage);
    }

    // ---- how it is made

    static void set_variant(Game& g, u32 row, i32 id) { g.ents_.set_shown(row, ed::parrot::kVariant, id); }

    // finalizeSpawn: any of the five; and no group of them has young ones (AgeableMobGroupData(false)).
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        if (row == kNone) return;
        set_variant(g, row, static_cast<i32>(g.random_int(static_cast<u32>(kVariants))));
        if (group.kind == SpawnGroup::kNone) group.kind = SpawnGroup::kAgeable, group.baby_chance = 0.0f;
        g.finalize_shared(slot, group, reason);
    }

    static bool no_mate(const Game&, u32, u32) { return false; }               // canMate: "return false"
    static bool no_young(Game&, u32, u32, Game::Offspring&) { return false; }  // getBreedOffspring: "return null"
    static bool flies_to_owner(const Game&, u32) { return true; }              // canFlyToOwner

    // applyImplicitComponent: PARROT_VARIANT
    static void components(Game& g, u32 row, const item::ItemStack& stack) {
        if (const i32 id = Game::stack_id(stack, item::component::kParrotVariant, static_cast<u32>(kVariants)); id >= 0)
            set_variant(g, row, id);
    }

    // "Variant": Variant.LEGACY_CODEC, "Codec.INT.xmap(Variant::byId, Variant::getId)" - byId: "ByIdMap.continuous(..., CLAMP)".
    static void loaded(Game& g, u32 row, ai::Mind&, const nbt::Tag& tag) {
        set_variant(g, row, std::clamp(int_or(tag, "Variant", 0), 0, kVariants - 1));
    }
    static void write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) {
        const i32 id = static_cast<i32>(g.ents_.shown(row, ed::parrot::kVariant));
        if (all || id != 0) w.put_int("Variant", id);
    }

    // ---- a hand on it

    // mobInteract: seeds, for one that is nobody's - one time in ten it is whose hand it was -; a cookie, for any; and its
    // owner's hand has it sit down or get up, unless it flies.
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const Inventory& inv = g.players_[pi].menu.inv;
        const item::ItemStack& held = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
        const u32 item = held.empty() ? kNone : held.item();
        if (!g.is_tame(row) && listed(mobs::parrot::kFood, item)) {
            g.use_up_food(row, pi, hand);
            if (const entity::Cold* c = g.ents_.cold(row); !(c && (c->bits & entity::cold::kSilent))) {
                const float up = g.random_float(), down = g.random_float();
                g.mob_play_sound(row, gen::sound::kEntityParrotEat, 1.0f, 1.0f + (up - down) * 0.2f);
            }
            g.try_to_tame(row, pi, 10);
            used = Game::Used::kSuccess;
            return true;
        }
        if (listed(mobs::parrot::kPoisonousFood, item)) {
            const entity::Handle self = g.ents_.handle(row);
            g.use_up_food(row, pi, hand);
            g.add_effect(row, entity::Effect{kPoisoned, static_cast<u8>(gen::effect::kPoison), 0});
            // "if (player.isCreative() || !isInvulnerable()) hurt(damageSources().playerAttack(player), Float.MAX_VALUE)"
            if ((row = g.ents_.resolve(self)) != kNone) {
                const entity::Cold* c = g.ents_.cold(row);
                if (g.players_[pi].instabuild() || !(c && (c->bits & entity::cold::kInvulnerable))) {
                    entity::DamageSource source;
                    source.type = dmg::kPlayerAttack;
                    source.cause = source.direct = g.ents_.slot[pi];
                    g.hurt(row, source, kMostDamage);
                }
            }
            used = Game::Used::kSuccess;
            return true;
        }
        if (!(g.ents_.flags[row] & entity::flag::kOnGround) || !g.is_tame(row) || !g.owned_by(row, pi)) return false;
        g.tell_to_sit(row, !g.told_to_sit(row));
        used = Game::Used::kSuccess;
        return true;
    }

    // ---- ParrotWanderGoal: a WaterAvoidingRandomFlyingGoal that would rather be in a tree

    static bool wander_can_use(T& t, const Row&, void* state) {
        return Goals::fly_about(t, *static_cast<StrollState*>(state), position);
    }

    // getPosition: out of water to any land within fifteen blocks; but for one time in a thousand on a tree near it, if there is
    // one - which is instead of the land, and is none where there is no tree -; else as whatever flies.
    static bool position(T& t, double out[3]) {
        bool found = t.self.in_water && ai::land_random_pos(Goals::pos_ask(t), 15, 15, out);
        if (t.next_float() >= kPrefersNoTree) found = tree(t, out);
        return found || Goals::flown_position(t, out);
    }

    // getTreePos: the first cell of those within three blocks and six up and down - along x, then y, then z - that is over leaves
    // or a log, with nothing in it nor over it; not the one it is in.
    static bool tree(T& t, double out[3]) {
        const world::Dimension& w = t.g.world_;
        const i32 x0 = floor_i(t.self.x - 3.0), y0 = floor_i(t.self.y - 6.0), z0 = floor_i(t.self.z - 3.0);
        const i32 x1 = floor_i(t.self.x + 3.0), y1 = floor_i(t.self.y + 6.0), z1 = floor_i(t.self.z + 3.0);
        const BlockPos mob{floor_i(t.self.x), floor_i(t.self.y), floor_i(t.self.z)};
        for (i32 z = z0; z <= z1; ++z)
            for (i32 y = y0; y <= y1; ++y)
                for (i32 x = x0; x <= x1; ++x) {
                    if (x == mob.x && y == mob.y && z == mob.z) continue;
                    if (!world::is_air(w.block(x, y, z))) continue;
                    const world::BlockState under = w.block(x, y - 1, z);
                    if (LIKELY(world::is_air(under)) || !world::is_air(w.block(x, y + 1, z))) continue;
                    if (world::block_info_of(under).kind != gen::block_kind::kLeaves &&
                        !listed(mobs::parrot::kLogs, world::block_of(under)))
                        continue;
                    out[0] = x + 0.5, out[1] = static_cast<double>(y), out[2] = z + 0.5;  // Vec3.atBottomCenterOf
                    return true;
                }
        return false;
    }

    // ---- LandOnOwnersShoulderGoal

    // The player it belongs to, where that is one that is here ("getOwner() instanceof ServerPlayer").
    static u32 owner(T& t) {
        const u32 who = t.g.owner_of(t.row);
        return who < t.g.players_.size() ? who : kNone;
    }

    // canUse, and with it canContinueToUse. (canSitOnShoulder: "rideCooldownCounter > 100", which counts its ticks since it was
    // made, or loaded, or came off a shoulder.)
    static bool land_can_use(T& t, const Row&, void*) {
        Game& g = t.g;
        const u32 who = owner(t);
        if (LIKELY(who == kNone) || g.told_to_sit(t.row)) return false;
        const phys::Body& body = g.movers_[g.ents_.slot[who]].body;
        return !g.players_[who].spectator() && !g.players_[who].flying && !body.in_water && !body.in_powder_snow &&
               static_cast<double>(g.tick_count_in_turn(t.slot)) > kSlowToSit;
    }

    // tick: once they touch it is on that shoulder, if one is free and its owner stands. (isInterruptable,
    // "!isSittingOnShoulder": by then it is gone.)
    static void land_tick(T& t, const Row&, void*) {
        Game& g = t.g;
        ParrotOwn& o = own<ParrotOwn>(t.mind, mobs::kClassParrot);
        if (o.landed || g.sits(t.row) || g.leashed(t.row)) return;
        const u32 who = owner(t);
        if (who != kNone && world::intersects(g.box_of(t.row), g.box_of(who))) o.landed = g.sit_on_shoulder(who, t.row);
    }

    // ---- FollowMobGoal: whatever other mob is about - the first of them that can be seen -, for as long as it is on its way
    // there

    static bool follow_can_use(T& t, const Row& row, void* state) {
        Game& g = t.g;
        const double reach = static_cast<double>(row.f[1]);  // areaSize
        const world::Aabb area =
            world::inflated(world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height), reach, reach, reach);
        u32 found = kNone;
        const auto look = [&](u32 slot) {
            const u32 other = g.ents_.by_slot(slot);
            if (found != kNone || other == kNone) return;
            const u32 type = g.ents_.type[other];
            if (type == t.mind.type || !entity_type::kInfo[type].mob) return;
            if (g.ents_.shared_flags[other] >> entity::shared_flag::kInvisible & 1) return;
            if (world::intersects(area, g.box_of(other)) && g.in_search(other, area)) found = other;
        };
        const double wide = static_cast<double>(std::max(g.push_half_width_, g.still_half_width_));
        const i32 x0 = g.push_cell_of(area.min[0] - wide), z0 = g.push_cell_of(area.min[2] - wide);
        const i32 x1 = g.push_cell_of(area.max[0] + wide), z1 = g.push_cell_of(area.max[2] + wide);
        g.push_grid_.for_each(x0, z0, x1, z1, look);
        g.still_grid_.for_each(x0, z0, x1, z1, look);
        if (found == kNone) return false;
        FollowMobState& s = *static_cast<FollowMobState*>(state);
        s.following = g.ents_.handle(found);
        Goals::place_of(t, s.following, s.at);
        return true;
    }

    static bool follow_can_continue(T& t, const Row& row, void* state) {
        FollowMobState& s = *static_cast<FollowMobState*>(state);
        if (!s.following || t.mind.nav.done()) return false;
        Goals::place_of(t, s.following, s.at);
        return distance_sqr(t.self, s.at) > static_cast<double>(row.f[0] * row.f[0]);
    }

    static void follow_start(T& t, const Row&, void* state) {
        static_cast<FollowMobState*>(state)->time_to_recalc = 0;
        Goals::wade(t, true);  // "oldWaterCost = getPathfindingMalus(WATER); setPathfindingMalus(WATER, 0.0f)"
    }

    static void follow_stop(T& t, const Row&, void* state) {
        static_cast<FollowMobState*>(state)->following = 0;
        ai::nav_stop(t.mind.nav, t.env.pool);
        Goals::wade(t, false);
    }

    static void follow_tick(T& t, const Row& row, void* state) {
        FollowMobState& s = *static_cast<FollowMobState*>(state);
        Game& g = t.g;
        if (!s.following || g.leashed(t.row)) return;
        Goals::place_of(t, s.following, s.at);
        ai::set_look_at(t.mind, s.at[0], s.at[3], s.at[2], 10.0f, static_cast<float>(t.self.max_head_x));
        if (--s.time_to_recalc > 0) return;
        s.time_to_recalc = ai::adjusted_tick_delay(10, (row.bits & mobs::kRowEveryTick) != 0);
        const double away = distance_sqr(t.self, s.at);
        if (away > static_cast<double>(row.f[0] * row.f[0])) {
            ai::nav_move_to_entity(t.mind, t.self, t.env, {floor_i(s.at[0]), floor_i(s.at[1]), floor_i(s.at[2])}, row.speed);
            return;
        }
        // It is there - and too near, or looked at: as far off again, the other way. ("distSqr <= (double) stopDistance": of the
        // square, not of what it is the square of. What it looks at is its feet, which a mob does that looks at no eyes.)
        ai::nav_stop(t.mind.nav, t.env.pool);
        const u32 other = g.ents_.resolve(s.following);
        const ai::Mind* its = other != kNone ? g.mind_of(g.ents_.slot[other]) : nullptr;
        const bool looked_at = its && its->look[0] == t.self.x && its->look[1] == t.self.y && its->look[2] == t.self.z;
        if (away <= static_cast<double>(row.f[0]) || looked_at)
            ai::nav_move_to(t.mind, t.self, t.env, t.self.x - (s.at[0] - t.self.x), t.self.y, t.self.z - (s.at[2] - t.self.z), 1,
                            row.speed);
    }
};

constinit const ClassHooks kHooksParrot = {
    .before = ClassCode<Parrot>::before,
    .after = ClassCode<Parrot>::after,
    .ambient = ClassCode<Parrot>::ambient,
    .hurt = ClassCode<Parrot>::hurt,
    .finalize = ClassCode<Parrot>::finalize,
    .may_mate = ClassCode<Parrot>::no_mate,
    .offspring = ClassCode<Parrot>::no_young,
    .loaded = ClassCode<Parrot>::loaded,
    .write = ClassCode<Parrot>::write,
    .flies_to_owner = ClassCode<Parrot>::flies_to_owner,
    .interact = ClassCode<Parrot>::interact,
    .components = ClassCode<Parrot>::components,
};

constinit const GoalOps kGoalOpsParrotWander = {.can_use = ClassCode<Parrot>::wander_can_use,
                                                .can_continue = Goals::stroll_can_continue,
                                                .start = Goals::stroll_start,
                                                .stop = Goals::stroll_stop,
                                                .state_size = sizeof(StrollState)};
constinit const GoalOps kGoalOpsLandOnOwnersShoulder = {.can_use = ClassCode<Parrot>::land_can_use,
                                                        .tick = ClassCode<Parrot>::land_tick};
constinit const GoalOps kGoalOpsFollowMob = {.can_use = ClassCode<Parrot>::follow_can_use,
                                             .can_continue = ClassCode<Parrot>::follow_can_continue,
                                             .start = ClassCode<Parrot>::follow_start,
                                             .stop = ClassCode<Parrot>::follow_stop,
                                             .tick = ClassCode<Parrot>::follow_tick,
                                             .state_size = sizeof(FollowMobState)};

}  // namespace server
