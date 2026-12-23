// SPDX-License-Identifier: GPL-3.0-or-later
// The vindicator (net.minecraft.world.entity.monster.illager.Vindicator, 26.3), and what it and every other is for being an
// illager, a raider and one that patrols. Its goals are rows (gen_mobs.PORTED_MOBS); here is what is its classes' own, each
// function named for the method it follows:
//   PatrollingMonster.removeWhenFarAway    one that patrols stays within 128 blocks of somebody (Game::despawn_check)
//   Raider.requiresCustomPersistence       ...and one that is of a raid wherever everybody is (Game::persistent)
//   Raider.updateNoActionTime              it counts itself idle three times as fast, light or not (Game::mob_before)
//   AbstractIllager.canAttack              no villager's child (Game::can_attack)
//   AbstractIllager.considersEntityAsAlly  no other illager: #illager_friends, where neither has a team (Game::considers_ally)
//   Vindicator.finalizeSpawn               an iron axe (Game::populate_equipment), and doors it would open
//   Vindicator.customServerAiStep          ...while a raid is about it, and until its first thought is over
//   Vindicator.setCustomName               one that is called Johnny goes for whatever lives:
//   Vindicator.VindicatorJohnnyAttackGoal  a NearestAttackableTargetGoal of any LivingEntity
//   add / readAdditionalSaveData of the three
// Its arms are its client's: Vindicator.getArmPose is ATTACKING while DATA_MOB_FLAGS_ID says it is aggressive, which its
// MeleeAttackGoal sets as every mob's does, CELEBRATING while IS_CELEBRATING, and CROSSED else.
// What it is of a raid and a patrol is every raider's: raids.cpp and goals_raid.cpp (docs/conventions/raids.md).
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"

#include "server/save/tag_values.hpp"
#include "text/text.hpp"

namespace server {

using namespace proto;

// ---------------------------------------------------------------------------- doors

// Vindicator.customServerAiStep: "getNavigation().setCanOpenDoors(level.isRaided(blockPosition()))". Where no raid is, what
// finalizeSpawn says of doors holds for one thought: the first way it looks for may lead through a shut one.
void Game::vindicator_step(MobTick& t) {
    t.way().nav.can_open_doors =
        UNLIKELY(!raids_.empty()) && raided({floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)});
}

// ---------------------------------------------------------------------------- one that is called Johnny

// Vindicator.setCustomName, of one that was given the name it has now by a name tag or by the stack of its egg: "if (!isJohnny
// && name != null && name.getString().equals("Johnny")) isJohnny = true" - and no other name makes it another. (One that a
// tag names is what "Johnny" says there: Entity.load sets the name before readAdditionalSaveData sets the flag over it.)
void Game::mob_named(u32 row) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (const auto fn = hooks_of(ents_.type[row]).named; UNLIKELY(fn != nullptr)) return fn(*this, row);
    if (!m || !is_a(*m, mobs::kClassVindicator)) return;
    const entity::Cold* c = ents_.cold(row);
    if (c && !c->name.empty() && text::Text::encoded(c->name).plain() == "Johnny")
        own<VindicatorOwn>(*m, mobs::kClassVindicator).johnny = true;
}

// Vindicator.VindicatorJohnnyAttackGoal: "super(mob, LivingEntity.class, 0, true, true, (target, level) ->
// target.attackable())" - it looks with every look of its selector, and draws nothing for it (goals_target.cpp:
// kOptLiving). canUse: "mob.isJohnny && super.canUse()".
bool Goals::johnny_can_use(T& t, const Row& row, void* state) {
    return own<VindicatorOwn>(t.mind, mobs::kClassVindicator).johnny && nearest_target_can_use(t, row, state);
}

// start: "super.start(); mob.setNoActionTime(0)".
void Goals::johnny_start(T& t, const Row& row, void* state) {
    nearest_target_start(t, row, state);
    t.mind.no_action_time = 0;
}

// ---------------------------------------------------------------------------- what is kept of it

// PatrollingMonster, Raider and Vindicator.readAdditionalSaveData.
Game::RaiderTag Game::read_raider_tag(nbt::Tag tag) {
    RaiderTag out;
    i32 at[3];
    if (three_ints(tag.get("patrol_target"), at)) out.patrol_target = {at[0], at[1], at[2]}, out.has_patrol_target = true;
    out.leader = bool_or(tag, "PatrolLeader", false);
    out.patrolling = bool_or(tag, "Patrolling", false);
    out.wave = int_or(tag, "Wave", 0);
    out.can_join_raid = bool_or(tag, "CanJoinRaid", false);
    if (const nbt::Tag raid = tag.get("RaidId"); raid.numeric()) out.raid = raid.int_value(), out.has_raid = true;
    out.johnny = bool_or(tag, "Johnny", false);
    return out;
}

void Game::raider_loaded(u32 row, const RaiderTag& tag) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassRaider)) return;
    RaiderOwn& o = own<RaiderOwn>(*m, mobs::kClassRaider);
    o.patrol_target = tag.patrol_target, o.has_patrol_target = tag.has_patrol_target;
    o.leader = tag.leader, o.patrolling = tag.patrolling;
    o.wave = tag.wave, o.can_join_raid = tag.can_join_raid;
    if (is_a(*m, mobs::kClassVindicator)) own<VindicatorOwn>(*m, mobs::kClassVindicator).johnny = tag.johnny;
    // "input.getInt("RaidId").ifPresent(raidId -> { raid = level.getRaids().get(raidId); if (raid != null) {
    // raid.addWaveMob(level, wave, this, false); if (isPatrolLeader()) raid.setLeader(wave, this); } })": of a number that no
    // raid has it is of none. (The last thing its tag does: what a leader has on its head is what it wears.)
    if (LIKELY(!tag.has_raid)) return;
    Raid* r = raid_by_id(tag.raid);
    o.raid = r ? r->id : 0;
    if (!r) return;
    enter_wave(*r, tag.wave, row, false);
    if (tag.leader) set_leader(*r, tag.wave, row);
}

// addAdditionalSaveData of the three. `all`: every key, as a vanilla server writes them (`/data get`); else what is not what
// a tag without the key reads as (a chunk's bytes).
void Game::write_raider_tag(u32 row, nbt::Writer& w, bool all) const {
    const ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassRaider)) return;
    const RaiderOwn& o = own<RaiderOwn>(*m, mobs::kClassRaider);
    if (o.has_patrol_target) {  // "output.storeNullable("patrol_target", BlockPos.CODEC, patrolTarget)"
        const i32 at[3] = {o.patrol_target.x, o.patrol_target.y, o.patrol_target.z};
        w.put_int_array("patrol_target", at);
    }
    if (all || o.leader) w.put_byte("PatrolLeader", o.leader);
    if (all || o.patrolling) w.put_byte("Patrolling", o.patrolling);
    if (all || o.wave != 0) w.put_int("Wave", o.wave);
    if (all || o.can_join_raid) w.put_byte("CanJoinRaid", o.can_join_raid);
    // "level.getRaids().getId(raid).ifPresent(id -> output.putInt("RaidId", id))": of a raid that was stopped nothing is said
    if (UNLIKELY(o.raid != 0) && raid_by_id(o.raid)) w.put_int("RaidId", o.raid);
    // "if (isJohnny) output.putBoolean("Johnny", true)"
    if (is_a(*m, mobs::kClassVindicator) && own<VindicatorOwn>(*m, mobs::kClassVindicator).johnny) w.put_byte("Johnny", 1);
}

}  // namespace server
