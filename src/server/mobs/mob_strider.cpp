// SPDX-License-Identifier: GPL-3.0-or-later
// A strider's own (net.minecraft.world.entity.monster.Strider, 26.3), each read from the jar:
//   tick                  how it sounds when it is tempted and when it panics; whether it shivers; and lava bears it
//   setSuffocating        off lava it shivers, and is a third slower
//   finalizeSpawn         one in thirty has a zombified piglin on it, one in ten of the others a young one of its own
//   and elsewhere: canStandOnFluid, getLiquidCollisionShape, checkFallDamage (gen_physics.LAVA_WALKERS: phys::Kind::lava_walker,
//     world::Who::lava), createNavigation (ai/navigation.cpp), getWalkTargetValue (Goals::walk_value), StriderGoToLavaGoal
//     (goals_blocks.cpp), getAmbientSound (Game::play_ambient_sound), canUseSlot and getSaddleEquipSound (pickup.cpp),
//     checkStriderSpawnRules and checkSpawnObstruction (spawn_rules.cpp), playStepSound (gen_steps), and all of it that is of who
//     sits on it: mobInteract, tickRidden, boost (mounts.cpp), its seat, its driver, where one gets off (gen_riding).
//
// It is no Monster: its class is an Animal's, though it lives in the nether and its package is the monsters'.
#include <bit>
#include <cmath>
#include <string_view>

#include "server/game.hpp"
#include "server/mobs/goals.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace entity_type = proto::gen::entity_type;
using entity::kNone;

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

// SUFFOCATING_MODIFIER: of its speed, a third off - "ADD_MULTIPLIED_BASE".
constexpr std::string_view kSuffocatingId = "minecraft:suffocating";
constexpr double kSuffocatingAmount = -0.3400000035762787;

// WrappedGoal.isRunning, of the one goal of a kind that a mind has ("temptGoal").
bool runs(const ai::Mind& m, u8 kind) {
    const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[m.type]];
    for (u32 left = m.running[0]; left; left &= left - 1)
        if (mobs::kRows[mob.goals + static_cast<u32>(std::countr_zero(left))].kind == kind) return true;
    return false;
}

}  // namespace

// "isPanicking() || isBeingTempted()": then it has no ambient sound - its tick makes others.
bool Game::strider_quiet(u32 row, const ai::Mind& m) const { return panicking(row) || runs(m, mobs::kGoalTempt); }

// Strider.setSuffocating: what its viewers see of it, and its speed. (Vanilla puts the modifier on anew every tick, the same
// object: AttributeInstance.addOrUpdateTransientModifier marks nothing then. No file keeps either.)
void Game::set_suffocating(u32 row, bool on) {
    if (ents_.mount_bit(row, entity::mount::kSuffocating) == on) return;
    ents_.set_mount_bit(row, entity::mount::kSuffocating, on);
    change_attribute(row, attr::kMovementSpeed, [&](entity::Attributes& at, u32 s) {
        at.remove_modifier(s, attr::kMovementSpeed, kSuffocatingId);
        if (on)
            at.add_modifier(s, attr::kMovementSpeed,
                            entity::make_modifier(kSuffocatingId, kSuffocatingAmount, attr::kAddMultipliedBase), false);
    });
}

// Strider.tick, before super's: "if (isBeingTempted() && random.nextInt(140) == 0) makeSound(STRIDER_HAPPY); else if
// (isPanicking() && random.nextInt(60) == 0) makeSound(STRIDER_RETREAT)"; and "if (!isNoAi()) setSuffocating(!(stateInside.is(
// STRIDER_WARM_BLOCKS) || stateOn.is(STRIDER_WARM_BLOCKS) || getFluidHeight(FluidTags.LAVA) > 0.0) && !(getVehicle() instanceof
// Strider strider && !strider.isSuffocating()))" - of the lava as its last tick found it.
void Game::strider_before(u32 slot, u32 row, const ai::Mind& m) {
    if (UNLIKELY(runs(m, mobs::kGoalTempt)) && random_int(140) == 0) {
        make_sound(row, gen::sound::kEntityStriderHappy);
    } else if (UNLIKELY(panicking(row)) && random_int(60) == 0) {
        make_sound(row, gen::sound::kEntityStriderRetreat);
    }
    if (no_ai(row)) return;
    const phys::Body& body = movers_[slot].body;
    const auto warm = [&] {
        const i32 x = floor_i(ents_.x[row]), z = floor_i(ents_.z[row]);
        // "getFluidHeight(FluidTags.LAVA) > 0.0"
        if (phys::fluid_height_of(body, world::fluid::kInLava) > 0 ||
            world::is(world_.block(x, floor_i(ents_.y[row]), z), mobs::kStriderWarm))
            return true;
        // getBlockStateOnLegacy: Entity.getOnPos(0.2f) - in the column of the block that holds it up, if one does. (One that is
        // that block itself, as a fence is, is no lava.)
        const i32 y = floor_i(ents_.y[row] - static_cast<double>(0.2f));
        return world::is(body.has_support ? world_.block(body.support[0], y, body.support[2]) : world_.block(x, y, z),
                         mobs::kStriderWarm);
    };
    const auto on_warm_strider = [&] {
        const u32 vehicle = vehicle_of(row);
        return vehicle != kNone && ents_.type[vehicle] == entity_type::kStrider &&
               !ents_.mount_bit(vehicle, entity::mount::kSuffocating);
    };
    set_suffocating(row, !warm() && !on_warm_strider());
}

// Strider.tick's last word, "floatStrider()": lava bears it (phys::float_on_lava). True: it rises, and does not rest.
// One at rest stands as its last tick left it, this in it: what holds it up is known, and what may change that wakes it.
bool Game::strider_after(u32 slot, u32 row) {
    phys::Body& body = movers_[slot].body;
    if (movers_[slot].asleep && body.on_ground && body.has_support) return false;
    if (!phys::is_in_lava(body)) return false;
    phys::Motion m = motion_of(row);
    phys::World w = phys_world(slot);
    const bool rises = phys::float_on_lava(w, kind_of(slot, row), m, body);
    if (rises)
        ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    else
        ents_.flags[row] |= entity::flag::kOnGround;
    return rises;
}

// Strider.finalizeSpawn, before AgeableMob's, of one that is grown up: "if (random.nextInt(30) == 0 &&
// level.isSpawningMonsters())" a zombified piglin rides it - young or not by a draw of its own, and with no chicken under it: the
// strider has a saddle on that it always drops, the piglin what steers it in its hand; "else if (random.nextInt(10) == 0)" a
// young strider sits on it; and else "groupData = new AgeableMobGroupData(0.5f)". In all three what the one before it left is put
// aside for a new group, of which it is the first ("spawnJockey ... return new AgeableMobGroupData(0.0f)"): AgeableMob's asks its
// chance of the second and on, so no strider is young for being one of a herd, whatever the chance says. But a rider that is not
// made ("if (jockey != null)": in peace no piglin is - EntityType.create asks canSpawn) leaves the group as it was, and nothing
// more is drawn.
void Game::finalize_strider(u32& row, SpawnGroup& group) {
    if (age_of(row) < 0) return;
    const u32 slot = ents_.slot[row];
    SpawnGroup made;
    made.kind = SpawnGroup::kAgeable;
    const auto jockey = [&](u32 type, SpawnGroup* theirs, auto&& before) {
        if (!can_spawn(type) || ents_.full()) return kNone;  // "type.create(level, JOCKEY)" is null
        const u32 its = summon(type, ents_.x[row], ents_.y[row], ents_.z[row], ents_.yaw[row]);
        u32 rider = ents_.by_slot(its);
        row = ents_.by_slot(slot);
        if (rider == kNone || row == kNone) return kNone;
        before(rider);
        finalize_spawn(its, theirs, SpawnReason::kOther);
        rider = ents_.by_slot(its), row = ents_.by_slot(slot);
        if (rider == kNone || row == kNone) return kNone;
        start_riding(rider, row, true, false);
        row = ents_.by_slot(slot);
        return ents_.by_slot(its);
    };
    if (random_int(30) == 0 && spawning_monsters()) {
        if (!can_spawn(entity_type::kZombifiedPiglin)) return;
        SpawnGroup theirs;  // "new Zombie.ZombieGroupData(Zombie.getSpawnAsBabyOdds(random), false)"
        theirs.kind = SpawnGroup::kZombie;
        theirs.baby = random_float() < 0.05f;
        theirs.can_spawn_jockey = false;
        const u32 piglin = jockey(entity_type::kZombifiedPiglin, &theirs, [](u32) {});
        if (piglin == kNone) return;
        set_mob_item(piglin, item::equip::kMainhand, ItemStack(gen::item::kWarpedFungusOnAStick, 1));
        if ((row = ents_.by_slot(slot)) == kNone) return;
        set_mob_item(row, item::equip::kSaddle, ItemStack(gen::item::kSaddle, 1));
        if ((row = ents_.by_slot(slot)) == kNone) return;
        ents_.make_cold(row).drop_chance[item::equip::kSaddle] = 2.0f;  // setGuaranteedDrop
        made.baby_chance = 0.0f;
    } else if (random_int(10) == 0) {
        if (jockey(entity_type::kStrider, nullptr, [&](u32 young) { set_age(young, -24000); }) == kNone) return;
        made.baby_chance = 0.0f;
    } else {
        made.baby_chance = 0.5f;
    }
    group = made;
}

}  // namespace server
