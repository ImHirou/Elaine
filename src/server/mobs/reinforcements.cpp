// SPDX-License-Identifier: GPL-3.0-or-later
// A zombie that is hurt calls another (docs/conventions/mob-ai.md, "A class's own code"): Zombie.hurtServer, read from
// the 26.3 jar. It is Zombie's, and nobody below it has one of its own: a husk calls a husk, a zombified piglin -
// whose chance is nought but for a leader's bonus - its kind.
//
// Where the other may stand is what natural spawning asks of a place (server/mobs/spawn_rules.cpp) with a reason of
// its own, SpawnReason::kReinforcement; what it is made as is finalizeSpawn's; the chance is an attribute that
// Game::zombie_attributes gave the caller, and both pay for the call with a modifier of it that stays.
//
// What is NOT here:
//   * a place in a chunk that does not tick. Vanilla asks a chunk that is loaded and does not tick as it is, and loads
//     one that is not there, there and then (Level.getBlockState, by LevelReader.getChunk's loadOrGenerate); here neither
//     is a place.
#include "server/mobs/goals.hpp"

#include PROTO_GEN_SPAWNING_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;

namespace {

constexpr u32 kNone = entity::kNone;

// Zombie.REINFORCEMENT_CALLER_CHARGE_ID, ZOMBIE_REINFORCEMENT_CALLEE_CHARGE: "new AttributeModifier(
// Identifier.withDefaultNamespace("reinforcement_callee_charge"), -0.05000000074505806, ADD_VALUE)" - the one was
// written as a float, what the caller pays ("existingAmount - 0.05") as a double.
constexpr std::string_view kCallerCharge = "minecraft:reinforcement_caller_charge";
constexpr std::string_view kCalleeCharge = "minecraft:reinforcement_callee_charge";
constexpr double kCalleePays = -0.05000000074505806, kCallerPays = 0.05;

constexpr u32 kTries = 50;
constexpr double kNoPlayerWithin = 7.0;

}  // namespace

// Zombie.hurtServer, behind LivingEntity's (Monster, PathfinderMob and Mob have none of their own): what hurt it may
// bring another - also the hit that killed it. (Whoever calls this holds no row over it: an entity may have been made.)
bool Game::zombie_hurt(u32 row, const DamageSource& source, float damage) {
    const entity::Handle self = ents_.handle(row);
    if (!hurt_living(row, source, damage)) return false;
    // "level.getDifficulty() == Difficulty.HARD" - asked first here: nothing before it draws.
    if (difficulty_ == Difficulty::kHard) call_reinforcement(self, source);
    return true;
}

void Game::call_reinforcement(entity::Handle self, const DamageSource& source) {
    u32 row = ents_.resolve(self);
    if (row == kNone) return;
    const ai::Mind* m = mind_of(ents_.slot[row]);
    if (m == nullptr) return;
    // "target = getTarget(); if (target == null && source.getEntity() instanceof LivingEntity) target = source.getEntity()"
    u32 target = target_of(row, *m);
    if (target == kNone && source.cause != entity::kNoEntity)
        if (const u32 by = ents_.by_slot(source.cause); by != kNone && living(by)) target = by;
    if (target == kNone) return;
    if (static_cast<double>(random_float()) >= ents_.attrs.value(ents_.slot[row], attr::kSpawnReinforcements)) return;
    if (!spawning_monsters() || ents_.full()) return;  // (full: "type.create(level, REINFORCEMENT) == null")

    const entity::Handle whom = ents_.handle(target);
    const u32 type = ents_.type[row];
    const i32 x = floor_int(ents_.x[row]), y = floor_int(ents_.y[row]), z = floor_int(ents_.z[row]);
    // "Mth.nextInt(random, 7, 40) * Mth.nextInt(random, -1, 1)"
    const auto away = [&] {
        const i32 far = 7 + static_cast<i32>(random_int(34));
        return far * (static_cast<i32>(random_int(3)) - 1);
    };
    for (u32 i = 0; i < kTries; ++i) {
        BlockPos at;
        at.x = x + away();
        at.y = y + away();
        at.z = z + away();
        const world::Chunk* chunk = world_.find(at.x >> 4, at.z >> 4);
        if (!chunk || !chunk->ticking) continue;
        if (!spawn_position_ok(type, at) || !check_spawn_rules(type, SpawnReason::kReinforcement, at)) continue;
        // "reinforcement.setPos(xt, yt, zt)": where four blocks meet, not the middle of one.
        const double px = static_cast<double>(at.x), py = static_cast<double>(at.y), pz = static_cast<double>(at.z);
        if (alive_player_within(px, py, pz, kNoPlayerWithin)) continue;
        // "level.isUnobstructed(reinforcement) && level.noCollision(reinforcement) && (reinforcement.canSpawnInLiquids()
        // || !level.containsAnyLiquid(reinforcement.getBoundingBox()))": the first and the last are what the
        // checkSpawnObstruction of these classes asks - a drowned's, which may spawn in liquids, the first alone.
        // (And the world border, which "noCollision(reinforcement)" asks of one that is there already.)
        const proto::gen::spawning::Type& its = proto::gen::spawning::kTypes[type];
        if (!spawn_box_free(type, SpawnReason::kReinforcement, px, py, pz) ||
            world::border_meets(world_.border(), px, pz,
                                world::entity_box(px, py, pz, its.scale * its.width, its.scale * its.height)) ||
            !mob_may_spawn(type, SpawnReason::kReinforcement, px, py, pz, false))
            continue;

        // (LivingEntity's constructor: "setYRot(random.nextFloat() * 6.2831855f)" - degrees, and so hardly a turn.)
        const u32 slot = summon(type, px, py, pz, random_float() * 6.2831855f);
        u32 made = ents_.by_slot(slot);
        if (made == kNone) return;
        if (ai::Mind* mind = mind_of(slot)) set_target(made, *mind, ents_.resolve(whom));
        finalize_spawn(slot, nullptr, SpawnReason::kReinforcement);
        // "attribute.removeModifier(CALLER_CHARGE); attribute.addPermanentModifier(CALLER_CHARGE, existingAmount - 0.05)"
        if ((row = ents_.resolve(self)) != kNone)
            change_attribute(row, attr::kSpawnReinforcements, [](entity::Attributes& a, u32 s) {
                double paid = 0.0;
                if (!a.modifier_value(s, attr::kSpawnReinforcements, kCallerCharge, paid)) paid = 0.0;
                a.remove_modifier(s, attr::kSpawnReinforcements, kCallerCharge);
                a.add_modifier(s, attr::kSpawnReinforcements,
                               entity::make_modifier(kCallerCharge, paid - kCallerPays, attr::kAddValue), true);
            });
        if ((made = ents_.by_slot(slot)) != kNone)
            change_attribute(made, attr::kSpawnReinforcements, [](entity::Attributes& a, u32 s) {
                a.add_modifier(s, attr::kSpawnReinforcements, entity::make_modifier(kCalleeCharge, kCalleePays, attr::kAddValue),
                               true);
            });
        return;
    }
}

// EntityGetter.hasNearbyAlivePlayer(x, y, z, range): one that is no spectator and lives, nearer than that.
bool Game::alive_player_within(double x, double y, double z, double range) const {
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (players_[pi].spectator() || !alive(pi) || (ents_.flags[pi] & entity::flag::kGone)) continue;
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        if (dx * dx + dy * dy + dz * dz < range * range) return true;
    }
    return false;
}

}  // namespace server
