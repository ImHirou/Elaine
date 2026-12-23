// SPDX-License-Identifier: GPL-3.0-or-later
// The vindicator (net.minecraft.world.entity.monster.illager.Vindicator, 26.3), and what it is for being an illager, a
// raider and one that patrols - of the classes of which it is the only one that thinks. Its goals are rows
// (gen_mobs.PORTED_MOBS); here is what is its classes' own, each function named for the method it follows:
//   PatrollingMonster.finalizeSpawn        six in a hundred lead, and wear the ominous banner - which they drop
//   PatrollingMonster.removeWhenFarAway    one that patrols stays within 128 blocks of somebody (Game::despawn_check)
//   Raider.updateNoActionTime              it counts itself idle three times as fast, light or not (Game::mob_before)
//   Raider.finalizeSpawn                   "CanJoinRaid", which is saved and asked by nobody
//   AbstractIllager.canAttack              no villager's child (Game::can_attack)
//   AbstractIllager.considersEntityAsAlly  no other illager: #illager_friends, where neither has a team (Game::can_target)
//   Vindicator.finalizeSpawn               an iron axe (Game::populate_equipment), and doors it would open
//   Vindicator.customServerAiStep          ...until its first thought is over, where no raid is
//   Vindicator.setCustomName               one that is called Johnny goes for whatever lives:
//   Vindicator.VindicatorJohnnyAttackGoal  a NearestAttackableTargetGoal of any LivingEntity
//   add / readAdditionalSaveData of the three
// Its arms are its client's: Vindicator.getArmPose is ATTACKING while DATA_MOB_FLAGS_ID says it is aggressive, which its
// MeleeAttackGoal sets as every mob's does, and CROSSED else - as AbstractIllager's is always - (CELEBRATING is a raid's that
// was won).
//
// What is NOT here: raids and patrols, and with them
//   * the goals that are rows and never run (gen_mobs.GOALS): the canUse of each answers no where no raid is and nothing
//     patrols, and draws nothing before it does. (Two do something first that nobody sees: RaiderOpenDoorGoal looks for its
//     door, RaiderMoveThroughVillageGoal forgets a place it has been to.) That it patrols a tag may say ("Patrolling"): it
//     is kept, and nothing is done about it;
//   * the raid it joins, its waves, its horn, its celebration (IS_CELEBRATING is never set), applyRaidBuffs' enchanted axe,
//     the banner it picks up (Raider.pickUpItem), "RaidId".
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"

#include "base/log.hpp"
#include "item/codec.hpp"
#include "nbt/snbt.hpp"
#include "server/save/tag_values.hpp"
#include "text/text.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
namespace equip = item::equip;

namespace {

constexpr u32 kNone = entity::kNone;

// What Game::can_attack asks by entity type is asked of the illagers that think: this one.
consteval u32 illagers_that_think() {
    u32 n = 0;
    for (const mobs::Mob& mob : mobs::kMobs) n += (mob.classes & mobs::kClassAbstractIllager) != 0;
    return n;
}
static_assert(illagers_that_think() == 1, "Game::can_attack asks AbstractIllager.canAttack of a vindicator alone");

// Raid.getOminousBannerInstance: a white banner with Raid.getBannerComponentPatch's four components. Read anew for every
// leader - six vindicators in a hundred -, and never kept: what a stack carries is a number of its thread's own store
// (item::Patches), and each dimension has a thread.
ItemStack ominous_banner() {
    ItemStack stack;
    base::ByteBuf bytes;
    nbt::SnbtError why;
    nbt::Doc doc;
    const bool read =
        nbt::read_snbt_fully(
            R"({id:"minecraft:white_banner",count:1,components:{)"
            R"("minecraft:banner_patterns":[{pattern:"minecraft:rhombus",color:"cyan"},)"
            R"({pattern:"minecraft:stripe_bottom",color:"light_gray"},{pattern:"minecraft:stripe_center",color:"gray"},)"
            R"({pattern:"minecraft:border",color:"light_gray"},{pattern:"minecraft:stripe_middle",color:"black"},)"
            R"({pattern:"minecraft:half_horizontal",color:"light_gray"},{pattern:"minecraft:circle",color:"light_gray"},)"
            R"({pattern:"minecraft:border",color:"black"}],)"
            R"("minecraft:tooltip_display":{hidden_components:["minecraft:banner_patterns"]},)"
            R"("minecraft:item_name":{translate:"block.minecraft.ominous_banner"},"minecraft:rarity":"uncommon"}})",
            bytes, why) &&
        doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
        item::stack_from_nbt(doc.root(), stack) == item::Verdict::kOk;
    if (!read) LOG_WARN("the ominous banner is no stack: %s", why.arg.c_str());
    return read ? stack : ItemStack{};
}

}  // namespace

// ---------------------------------------------------------------------------- as it is made

// Raider.finalizeSpawn, and PatrollingMonster's behind it - both before Mob's: "setCanJoinRaid(!is(EntityTypes.WITCH) ||
// spawnReason != NATURAL)"; then, of one that no patrol, event or structure makes, "level.getRandom().nextFloat() < 0.06f &&
// canBeLeader()" - and a leader has the banner on its head, by a chance of two to drop it: it always does, and whole.
// (No reason here is one of the three: a mansion's vindicators are finalized where the mansion is placed, worldgen/mobs.cpp.)
void Game::finalize_raider(u32 row) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassRaider)) return;
    RaiderOwn& o = own<RaiderOwn>(*m, mobs::kClassRaider);
    o.can_join_raid = true;  // (a witch is no raider that thinks)
    // (A new one leads nobody yet. One that a spawn egg's tag makes a leader has no banner for it: the tag is loaded behind
    // this.)
    o.leader = random_float() < 0.06f;
    if (!o.leader) return;
    set_mob_item(row, equip::kHead, ominous_banner());
    ents_.make_cold(row).drop_chance[equip::kHead] = 2.0f;
}

// Vindicator.customServerAiStep: "getNavigation().setCanOpenDoors(level.isRaided(blockPosition()))" - of no raid, no. So
// what finalizeSpawn says of doors holds for one thought: the first way it looks for may lead through a shut one.
void Game::vindicator_step(MobTick& t) { t.way().nav.can_open_doors = false; }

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

// PatrollingMonster, Raider and Vindicator.readAdditionalSaveData ("RaidId" names a raid, and there is none).
Game::RaiderTag Game::read_raider_tag(nbt::Tag tag) {
    RaiderTag out;
    i32 at[3];
    if (three_ints(tag.get("patrol_target"), at)) out.patrol_target = {at[0], at[1], at[2]}, out.has_patrol_target = true;
    out.leader = bool_or(tag, "PatrolLeader", false);
    out.patrolling = bool_or(tag, "Patrolling", false);
    out.wave = int_or(tag, "Wave", 0);
    out.can_join_raid = bool_or(tag, "CanJoinRaid", false);
    out.johnny = bool_or(tag, "Johnny", false);
    return out;
}

void Game::raider_loaded(u32 row, const RaiderTag& tag) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassRaider)) return;
    own<RaiderOwn>(*m, mobs::kClassRaider) = {.patrol_target = tag.patrol_target,
                                              .has_patrol_target = tag.has_patrol_target,
                                              .leader = tag.leader,
                                              .patrolling = tag.patrolling,
                                              .can_join_raid = tag.can_join_raid,
                                              .wave = tag.wave};
    if (is_a(*m, mobs::kClassVindicator)) own<VindicatorOwn>(*m, mobs::kClassVindicator).johnny = tag.johnny;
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
    // "if (isJohnny) output.putBoolean("Johnny", true)"
    if (is_a(*m, mobs::kClassVindicator) && own<VindicatorOwn>(*m, mobs::kClassVindicator).johnny) w.put_byte("Johnny", 1);
}

}  // namespace server
