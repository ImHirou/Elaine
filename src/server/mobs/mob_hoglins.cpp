// SPDX-License-Identifier: GPL-3.0-or-later
// The zoglin, the hoglin it was, and what both have of HoglinBase (net.minecraft.world.entity.monster.Zoglin,
// monster.hoglin.Hoglin, HoglinAi, HoglinBase, ai.sensing.HoglinSpecificSensor, 26.3): the mobs that fight with a Brain.
// Their brains' rows are generated (gen_brains.BRAINS); what is their classes' own is here, each function named for the
// method it follows:
//   Zoglin.updateActivity (customServerAiStep, behind its brain's tick)   FIGHT while it is after somebody, else
//                                                                         IDLE; angry when a fight begins
//   Zoglin.doHurtTarget, HoglinBase.hurtAndThrowTarget, throwTarget       its blow, and where that throws
//   Zoglin.hurtServer                                                     who hurt it, it is after
//   Zoglin.blockedByItem                                                  a shield that kept it off is thrown too
//   Zoglin.finalizeSpawn, setBaby, getAmbientSound, IsBaby
//   HoglinAi.updateActivity (Hoglin.customServerAiStep)                   FIGHT, else AVOID, else IDLE: heard as it changes
//   Hoglin.customServerAiStep, isConverting, finishConversion             fifteen seconds outside the nether: a zoglin
//   Hoglin.doHurtTarget, HoglinAi.onHitTarget                             it hits, and every grown one it sees is told
//   Hoglin.hurtServer, HoglinAi.wasHurtBy, maybeRetaliate                 it hits back and tells them - a young one flees
//   HoglinAi.broadcastAttackTarget, broadcastRetreat, setAvoidTarget      ...what they are told, and what they do about it
//   HoglinSpecificSensor.doTick                                           what repels it; who of its kind, and of piglins,
//                                                                         it sees
//   Hoglin.ageBoundaryReached, its three keys (addAdditionalSaveData)
// and elsewhere: finalizeSpawn, getBreedOffspring, canFallInLove (server/mobs/mob_animals.cpp), mobInteract
// (Game::interact_on), getWalkTargetValue (Goals::walk_value, Game::walk_target_value), blockedByItem
// (Game::apply_item_blocking), getBaseExperienceReward (Game::experience_reward).
//
// What is NOT here:
//   * attackAnimationRemainingTicks: a client's (it is told with the entity event of the blow), and so is the shaking of
//     one that converts, which no packet tells: HoglinRenderer.isShaking asks Hoglin.isConverting of the client's own
//     entity - DATA_IMMUNE_TO_ZOMBIFICATION, NoAI's flag and the place (read in the client's jar);
//   * the piglins, whose brains are not built (docs/conventions/mob-ai.md, "The Brain"): one that stands there is seen,
//     counted, kept away from and fled from, and nobody hunts a hoglin (canBeHunted is kept, and not asked). What is
//     behind a piglin's mind is not read either: a young one (its IsBaby) is counted, and kept away from, as a grown one;
//   * the young ones of a bastion: a hoglin that a structure places draws whether it is young (worldgen/template.cpp) and
//     nothing is made of it. It goes with the mobs of structures, of which none is made yet.
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

#include "server/mobs/behaviors.hpp"

#include "phys/mth.hpp"
#include "server/dimensions.hpp"
#include "world/block.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace cold = entity::cold;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;

namespace {

constexpr i32 kConversionTime = 300;  // Hoglin.CONVERSION_TIME
constexpr i64 kAttackDuration = 200;  // HoglinAi.ATTACK_DURATION, and the zoglin's
constexpr double kBabyDamage = 0.5;   // BABY_ATTACK_DAMAGE, of both
constexpr double kGrownDamage = 6.0;  // Hoglin.ATTACK_DAMAGE

// Entity.distanceToSqr(entity)
double distance_sqr(const entity::Store& ents, u32 from, u32 to) {
    const double dx = ents.x[from] - ents.x[to], dy = ents.y[from] - ents.y[to], dz = ents.z[from] - ents.z[to];
    return dx * dx + dy * dy + dz * dz;
}

// BlockTags.HOGLIN_REPELLENTS, of a state: the states of four blocks, each a run of them.
struct Run {
    u32 first, count;
};
bool repels(world::BlockState s) {
    static const auto runs = [] {
        std::array<Run, std::size(mobs::kHoglinRepellents)> made{};
        for (usize i = 0; i < made.size(); ++i) {
            const world::BlockInfo& info = world::block_info(mobs::kHoglinRepellents[i]);
            made[i] = {info.first_state, info.state_count};
        }
        return made;
    }();
    for (const Run& r : runs)
        if (static_cast<u32>(s) - r.first < r.count) return true;
    return false;
}
// LevelChunkSection.maybeHas: whether a section's palette has one. (A state whose blocks are all gone may be in it
// still: then its cells are looked at, and none is found.)
bool may_repel(const world::Section& s) {
    if (s.bits == 0) return repels(s.single);
    if (s.bits > world::Section::kMaxPaletteBits) return true;
    return std::any_of(s.palette, s.palette + s.palette_len, repels);
}
// The first cell of #hoglin_repellents as BlockPos.withinBoxByManhattanDistance(origin, 8, 4, 8) hands them out: by how
// far it is in steps, then from -x, from -y, and z before -z.
bool nearest_repellent(const world::Dimension& blocks, BlockPos origin, BlockPos& found) {
    constexpr i32 kReachXz = 8, kReachY = 4, kDepth = kReachXz + kReachY + kReachXz;
    // The sections the box touches: two each way at the most (17 cells, 9 cells).
    const i32 cx = (origin.x - kReachXz) >> 4, cz = (origin.z - kReachXz) >> 4, cy = (origin.y - kReachY) >> 4;
    const world::Section* may[8] = {};
    bool any = false;
    for (i32 i = 0; i < 4; ++i) {
        const world::Chunk* c = blocks.find(cx + (i & 1), cz + (i >> 1));
        if (!c) continue;
        for (i32 k = 0; k < 2; ++k) {
            const u32 si = static_cast<u32>(cy + k - (blocks.min_y() >> 4));
            if (si < blocks.sections() && may_repel(c->sections[si])) may[i | k << 2] = &c->sections[si], any = true;
        }
    }
    if (LIKELY(!any)) return false;
    for (i32 depth = 0; depth <= kDepth; ++depth) {
        const i32 max_x = std::min(kReachXz, depth);
        for (i32 x = -max_x; x <= max_x; ++x) {
            const i32 max_y = std::min(kReachY, depth - std::abs(x));
            for (i32 y = -max_y; y <= max_y; ++y) {
                const i32 z = depth - std::abs(x) - std::abs(y);
                if (z > kReachXz) continue;
                for (const i32 zz : {z, -z}) {
                    const i32 px = origin.x + x, py = origin.y + y, pz = origin.z + zz;
                    const world::Section* s = may[((px >> 4) - cx) | ((pz >> 4) - cz) << 1 | ((py >> 4) - cy) << 2];
                    if (s && repels(s->get(static_cast<u32>(px & 15), static_cast<u32>(py & 15), static_cast<u32>(pz & 15)))) {
                        found = {px, py, pz};
                        return true;
                    }
                    if (z == 0) break;  // (its mirror is itself)
                }
            }
        }
    }
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------- the zoglin

// customServerAiStep, behind "getBrain().tick(level, this)": updateActivity.
void Game::zoglin_step(MobTick& t) {
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const u8 old = ai::active_non_core(b);
    // "brain.setActiveActivityToFirstValid(ImmutableList.of(Activity.FIGHT, Activity.IDLE))"
    ai::set_active_to_first_valid(b, d, {d.type->update, d.type->update_count});
    if (ai::active_non_core(b) == mobs::kActivityFight && old != mobs::kActivityFight)
        make_sound(t.row, gen::sound::kEntityZoglinAngry);  // playAngrySound
    set_aggressive(t.row, ai::has_memory(b, d, mobs::kMemoryAttackTarget));
}

// HoglinBase.throwTarget(body, target): thrown away from it by what its ATTACK_KNOCKBACK has over the target's
// KNOCKBACK_RESISTANCE - by a part of it that is drawn, a little to a side that is drawn, and up by another part.
// (The side is "yRot(horizontalPushAngle)": an angle in degrees handed to what takes radians - as vanilla does.)
void Game::hoglin_throw(u32 row, u32 target) {
    const double power = ents_.attrs.value(ents_.slot[row], attr::kAttackKnockback) -
                         ents_.attrs.value(ents_.slot[target], attr::kKnockbackResistance);
    if (!(power > 0.0)) return;
    const double xd = ents_.x[target] - ents_.x[row], zd = ents_.z[target] - ents_.z[row];
    const float angle = static_cast<float>(static_cast<i32>(random_int(21)) - 10);
    const double horizontal = power * static_cast<double>(random_float() * 0.5f + 0.2f);
    // "new Vec3(xd, 0, zd).normalize().scale(horizontalScale).yRot(horizontalPushAngle)"
    const double length = std::sqrt(xd * xd + 0.0 * 0.0 + zd * zd);
    const double nx = length < 9.999999747378752E-6 ? 0.0 : xd / length, nz = length < 9.999999747378752E-6 ? 0.0 : zd / length;
    const double sx = nx * horizontal, sz = nz * horizontal;
    const double c = static_cast<double>(phys::mth_cos(static_cast<double>(angle)));
    const double s = static_cast<double>(phys::mth_sin(static_cast<double>(angle)));
    const double vertical = power * static_cast<double>(random_float()) * 0.5;
    mark_hurt(target);  // "target.syncVelocity = true" (and what a player stands with: Game::mark_hurt)
    push(target, sx * c + sz * s, vertical, sz * c - sx * s);
}

// HoglinBase.hurtAndThrowTarget(level, body, target): a grown one's damage is half its ATTACK_DAMAGE and a draw below the
// whole of it, as a mob's attack; a hit that came through sets off what enchantments do about one, and a grown one
// throws what it hit. True: it came through.
bool Game::hoglin_hurt_and_throw(MobTick& t, u32 target, bool baby) {
    const u32 slot = t.slot;
    const entity::Handle victim = ents_.handle(target);
    const float attack = static_cast<float>(ents_.attrs.value(slot, attr::kAttackDamage));
    float damage = attack;
    if (!baby && static_cast<i32>(attack) > 0)
        damage = attack / 2.0f + static_cast<float>(random_int(static_cast<u32>(static_cast<i32>(attack))));
    DamageSource source;
    source.type = dmg::kMobAttack;
    source.cause = source.direct = slot;
    const ItemStack weapon = equipment(t.row, item::equip::kMainhand);  // (DamageSource.getWeaponItem: what it holds)
    const bool was_hurt = hurt(target, source, damage);
    if (UNLIKELY((t.row = ents_.by_slot(slot)) == kNone)) return was_hurt;
    if (!was_hurt) return false;
    post_attack_effects(victim, source, &weapon);  // EnchantmentHelper.doPostAttackEffects
    if (UNLIKELY((t.row = ents_.by_slot(slot)) == kNone)) return true;
    if (!baby && (target = ents_.resolve(victim)) != kNone) hoglin_throw(t.row, target);
    return true;
}

// Zoglin.doHurtTarget(level, target): the blow is shown and heard, and is HoglinBase's.
bool Game::zoglin_attack(MobTick& t, u32 target) {
    if (!living(target)) return false;
    entity_event(t.row, 4);
    make_sound(t.row, gen::sound::kEntityZoglinAttack);
    return hoglin_hurt_and_throw(t, target, baby_zombie(t.row));
}

// BehaviorUtils.isOtherTargetMuchFurtherAwayThanCurrentAttackTarget(body, other, 4.0): of one that is after nobody, no.
bool Behaviors::much_further_than_target(const Game& g, u32 row, const ai::Brain& b, const ai::BrainDef& d, u32 other) {
    const ai::Memory* now = ai::memory_of(b, d, mobs::kMemoryAttackTarget);
    const u32 current = now ? g.ents_.resolve(now->v.entity) : entity::kNone;
    if (current == entity::kNone) return false;
    return distance_sqr(g.ents_, row, other) > distance_sqr(g.ents_, row, current) + 4.0 * 4.0;
}

// Zoglin.hurtServer, behind LivingEntity's, of a hit that came through: what lives and is behind it - if it may
// be attacked, and is not much further off than the one it is after already
// (BehaviorUtils.isOtherTargetMuchFurtherAwayThanCurrentAttackTarget(this, attacker, 4.0)) - it is after now, for
// two hundred ticks (setAttackTarget).
void Game::zoglin_hurt(u32 row, const DamageSource& source) {
    ai::Mind* mind = mind_of(ents_.slot[row]);
    ai::Brain* b = mind ? brain_of(*mind) : nullptr;
    if (!b || source.cause == entity::kNoEntity) return;
    const u32 attacker = ents_.by_slot(source.cause);
    if (attacker == kNone || !living(attacker) || !can_attack(row, attacker)) return;
    const ai::BrainDef& d = brain_def(b->def);
    if (Behaviors::much_further_than_target(*this, row, *b, d, attacker)) return;
    ai::erase_memory(*b, d, mobs::kMemoryCantReachWalkTargetSince);
    ai::set_entity(*b, d, mobs::kMemoryAttackTarget, ents_.handle(attacker), kAttackDuration);
    wake(ents_.slot[row]);
}

// Zoglin.setBaby: DATA_BABY_ID - a client makes it small - and one that is made a baby hits for half a point
// ("getAttribute(ATTACK_DAMAGE).setBaseValue(0.5)": one that is made grown again keeps that).
void Game::set_baby_zoglin(u32 row, bool baby) {
    ents_.set_monster(row, cold::kBabyZombie, baby, ed::zoglin::kBaby);
    if (baby)
        change_attribute(row, attr::kAttackDamage,
                         [](entity::Attributes& at, u32 s) { at.set_base(s, attr::kAttackDamage, kBabyDamage); });
    wake(ents_.slot[row]);
}

// ---------------------------------------------------------------------------- the hoglin: its turn

// Hoglin.isConverting: "!isImmuneToZombification() && !isNoAi() && level().environmentAttributes()
// .getValue(EnvironmentAttributes.PIGLINS_ZOMBIFY, position())" - which is its dimension's alone (gen.py looks that no
// biome and no timeline says anything of it).
bool Game::hoglin_converting(u32 row) const {
    return !ents_.monster(row, cold::kImmuneToZombification) && !no_ai(row) && type_of(kDimensions[dimension_]).piglins_zombify;
}

// HoglinAi.isPacified, of one a hand is on (Hoglin.canFallInLove).
bool Game::hoglin_pacified(u32 row) const {
    const ai::Mind* m = mind_of(ents_.slot[row]);
    const ai::Brain* b = m ? brain_of(*m) : nullptr;
    return b && ai::has_memory(*b, brain_def(b->def), mobs::kMemoryPacified);
}

// HoglinAi.getSoundForCurrentActivity, getSoundForActivity: it shies while it flees and while it becomes a zoglin, is angry
// while it is after somebody, and shies again where something repels it.
u32 Game::hoglin_sound(u32 row, const ai::Mind& mind) const {
    const ai::Brain* b = brain_of(mind);
    const u8 activity = b ? ai::active_non_core(*b) : ai::kNoActivity;
    if (activity == ai::kNoActivity) return mobs::kNoSound;
    if (activity == mobs::kActivityAvoid || hoglin_converting(row)) return gen::sound::kEntityHoglinRetreat;
    if (activity == mobs::kActivityFight) return gen::sound::kEntityHoglinAngry;
    return ai::has_memory(*b, brain_def(b->def), mobs::kMemoryNearestRepellent) ? gen::sound::kEntityHoglinRetreat
                                                                                : gen::sound::kEntityHoglinAmbient;
}

// Hoglin.customServerAiStep, behind "getBrain().tick(level, this)": HoglinAi.updateActivity; then, for as long as it
// converts, it counts - over three hundred it is heard, and is a zoglin (finishConversion: Mob.convertTo with
// ConversionParams.single(this, true, false) - what it wears it keeps, and picks nothing up for it - and ten seconds of
// NAUSEA). One that could not be made leaves it as it is, and it tries again in its next tick, heard again, as vanilla's does.
void Game::hoglin_step(MobTick& t) {
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const u8 old = ai::active_non_core(b);
    // "brain.setActiveActivityToFirstValid(ImmutableList.of(Activity.FIGHT, Activity.AVOID, Activity.IDLE))"
    ai::set_active_to_first_valid(b, d, {d.type->update, d.type->update_count});
    if (ai::active_non_core(b) != old)
        if (const u32 sound = hoglin_sound(t.row, t.mind); sound != mobs::kNoSound) make_sound(t.row, sound);
    set_aggressive(t.row, ai::has_memory(b, d, mobs::kMemoryAttackTarget));
    HoglinOwn& h = own<HoglinOwn>(t.mind, mobs::kClassHoglin);
    if (!hoglin_converting(t.row)) {
        h.time_in_overworld = 0;
        return;
    }
    // (A tag's number: any int, and Java's wraps.)
    h.time_in_overworld = static_cast<i32>(static_cast<u32>(h.time_in_overworld) + 1u);
    if (LIKELY(h.time_in_overworld <= kConversionTime)) return;
    make_sound(t.row, gen::sound::kEntityHoglinConvertedToZombified);
    if (const u32 made = convert_mob(t.row, entity_type::kZoglin, true, false); made != kNone)
        add_effect(ents_.by_slot(made), entity::Effect{200, gen::effect::kNausea, 0});
    t.row = ents_.by_slot(t.slot);  // (kNone: it is another now)
}

// ---------------------------------------------------------------------------- what it knows

// HoglinSpecificSensor.doTick: the nearest of #hoglin_repellents; then, of those it sees that are grown, the first piglin -
// a Piglin, no brute - and how many there are, and every hoglin.
//
// The nearest: "level.findBlocksInBoxByManhattanDistance(body.blockPosition(), 8, 4).filterState(...).findFirst()" - the
// first in the order BlockPos.withinBoxByManhattanDistance walks the box in, of 17 x 9 x 17 cells. Vanilla asks a
// section's palette first whether there can be one in it (LevelChunkSection.maybeHas), and so does this: the box touches
// eight sections at the most, and where no palette has one - nearly everywhere - no cell is looked at. A chunk that is
// not loaded holds none, and is not asked for.
void Behaviors::sense_hoglins(T& t) {
    Game& g = t.g;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    if (proto::BlockPos at; nearest_repellent(g.world_, {floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)}, at))
        ai::set_pos(b, d, mobs::kMemoryNearestRepellent, at);
    else
        ai::erase_memory(b, d, mobs::kMemoryNearestRepellent);
    u32 piglin = entity::kNone, piglins = 0, hoglins = 0;
    if (ai::Memory* seen = ai::memory_of(b, d, mobs::kMemoryNearestVisibleLivingEntities)) {
        ai::EntityList& list = seen->v.list;
        ai::EntityList* adults = ai::list_memory(b, d, mobs::kMemoryNearestVisibleAdultHoglins, list.count);
        for (u32 i = 0; i < list.count; ++i) {
            const u32 row = g.ents_.resolve(list.items[i]);
            if (row == entity::kNone) continue;
            const u32 type = g.ents_.type[row];
            if ((type != entity_type::kPiglin && type != entity_type::kHoglin) || is_baby(g, row)) continue;
            if (!visible_at(t, list, i, row)) continue;
            if (type == entity_type::kPiglin) {
                if (piglins++ == 0) piglin = row;
            } else {
                if (adults) adults->items[hoglins] = list.items[i];
                ++hoglins;
            }
        }
        if (adults) adults->count = hoglins;
        ai::commit_list(b, d, mobs::kMemoryNearestVisibleAdultHoglins);
    } else {
        ai::erase_memory(b, d, mobs::kMemoryNearestVisibleAdultHoglins);
    }
    if (piglin != entity::kNone)
        ai::set_remembered(b, d, mobs::kMemoryNearestVisibleAdultPiglin, remember(g, piglin));
    else
        ai::erase_memory(b, d, mobs::kMemoryNearestVisibleAdultPiglin);
    ai::set_number(b, d, mobs::kMemoryVisibleAdultPiglinCount, static_cast<i32>(piglins));
    ai::set_number(b, d, mobs::kMemoryVisibleAdultHoglinCount, static_cast<i32>(hoglins));
}

// HoglinAi.isPosNearNearestRepellent(body, pos): "repellentPos.closerThan(pos, 8.0)" - of Vec3i, by its low corner.
bool Behaviors::near_repellent(const T& t, proto::BlockPos pos) {
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestRepellent);
    if (!m) return false;
    const double dx = static_cast<double>(m->v.pos.x) - static_cast<double>(pos.x);
    const double dy = static_cast<double>(m->v.pos.y) - static_cast<double>(pos.y);
    const double dz = static_cast<double>(m->v.pos.z) - static_cast<double>(pos.z);
    return dx * dx + dy * dy + dz * dz < 8.0 * 8.0;
}

// HoglinAi.piglinsOutnumberHoglins: a young one never says so; the hoglins it sees, and itself.
bool Behaviors::piglins_outnumber(const Game& g, u32 row, const ai::Brain& b, const ai::BrainDef& d) {
    if (is_baby(g, row)) return false;
    const ai::Memory* piglins = ai::memory_of(b, d, mobs::kMemoryVisibleAdultPiglinCount);
    const ai::Memory* hoglins = ai::memory_of(b, d, mobs::kMemoryVisibleAdultHoglinCount);
    return (piglins ? piglins->v.number : 0) > (hoglins ? hoglins->v.number : 0) + 1;
}

// ---------------------------------------------------------------------------- ...and whom it is after, or flees from

// HoglinAi.setAvoidTarget: after nobody, walking nowhere, and away from them for five to twenty seconds
// ("RETREAT_DURATION.sample(body.level().getRandom())": UniformInt.of(100, 400)).
void Behaviors::hoglin_avoids(Game& g, ai::Brain& b, const ai::BrainDef& d, const ai::Remembered& whom) {
    ai::erase_memory(b, d, mobs::kMemoryAttackTarget);
    ai::erase_memory(b, d, mobs::kMemoryWalkTarget);
    ai::set_remembered(b, d, mobs::kMemoryAvoidTarget, whom, static_cast<i64>(g.random_int(301)) + 100);
}

// HoglinAi.retreatFromNearestTarget: from the nearest of the new one, the one it flees from already and the one it is after
// (BehaviorUtils.getNearestTarget, twice: of two as near, the new one). One it is after and that is gone is not asked for:
// where it was is not kept, and its fight lets it be within the tick (StopAttackingIfTargetInvalid).
void Behaviors::hoglin_retreats(Game& g, u32 row, ai::Brain& b, const ai::BrainDef& d, u32 from) {
    const auto distance = [&](const ai::Remembered& who) {
        const double dx = g.ents_.x[row] - who.at[0], dy = g.ents_.y[row] - who.at[1], dz = g.ents_.z[row] - who.at[2];
        return dx * dx + dy * dy + dz * dz;
    };
    ai::Remembered nearest = remember(g, from);
    if (ai::Memory* m = ai::memory_of(b, d, mobs::kMemoryAvoidTarget)) {
        refresh(g, m->v.who);
        if (distance(m->v.who) < distance(nearest)) nearest = m->v.who;
    }
    if (const ai::Memory* m = ai::memory_of(b, d, mobs::kMemoryAttackTarget))
        if (const u32 current = g.ents_.resolve(m->v.entity); current != entity::kNone)
            if (const ai::Remembered who = remember(g, current); distance(who) < distance(nearest)) nearest = who;
    hoglin_avoids(g, b, d, nearest);
}

// HoglinAi.setAttackTarget
void Behaviors::hoglin_attacks(ai::Brain& b, const ai::BrainDef& d, u64 whom) {
    ai::erase_memory(b, d, mobs::kMemoryCantReachWalkTargetSince);
    ai::erase_memory(b, d, mobs::kMemoryBreedTarget);
    ai::set_entity(b, d, mobs::kMemoryAttackTarget, whom, kAttackDuration);
}

namespace {

// HoglinAi.getVisibleAdultHoglins(body).forEach(...): each grown one that `b` last saw and that is still there, by its row.
template <class F>
void each_seen_hoglin(const entity::Store& ents, const ai::Brain& b, const ai::BrainDef& d, F&& tell) {
    const ai::Memory* m = ai::memory_of(b, d, mobs::kMemoryNearestVisibleAdultHoglins);
    if (!m) return;
    const ai::EntityList& list = m->v.list;
    for (u32 i = 0; i < list.count; ++i)
        if (const u32 row = ents.resolve(list.items[i]); row != entity::kNone) tell(row);
}

}  // namespace

// HoglinAi.broadcastAttackTarget, setAttackTargetIfCloserThanCurrent: each of them that is not passive is after the nearer
// of the one it is after and this one, anew (of two as near, this one - and where the other is gone, this one).
void Behaviors::tell_hoglins_to_attack(Game& g, ai::Brain& b, const ai::BrainDef& d, u32 whom) {
    each_seen_hoglin(g.ents_, b, d, [&](u32 row) {
        ai::Brain* its;
        const ai::BrainDef* def;
        if (!brain_at(g, row, its, def) || ai::has_memory(*its, *def, mobs::kMemoryPacified)) return;
        u32 nearest = whom;
        if (const ai::Memory* now = ai::memory_of(*its, *def, mobs::kMemoryAttackTarget)) {
            const u32 current = g.ents_.resolve(now->v.entity);
            if (current != entity::kNone && distance_sqr(g.ents_, row, current) < distance_sqr(g.ents_, row, whom))
                nearest = current;
        }
        hoglin_attacks(*its, *def, g.ents_.handle(nearest));
    });
}

// HoglinAi.broadcastRetreat
void Behaviors::tell_hoglins_to_retreat(Game& g, ai::Brain& b, const ai::BrainDef& d, u32 from) {
    each_seen_hoglin(g.ents_, b, d, [&](u32 row) {
        ai::Brain* its;
        const ai::BrainDef* def;
        if (brain_at(g, row, its, def)) hoglin_retreats(g, row, *its, *def, from);
    });
}

// ---------------------------------------------------------------------------- it hits, and is hit

// Hoglin.doHurtTarget(level, target): shown and heard; then, before the blow lands, HoglinAi.onHitTarget - of a grown one:
// a piglin, where there are more of those than of its own, it and every grown one it sees flee from; whoever else, they
// are all after - and the blow, HoglinBase's.
bool Game::hoglin_attack(MobTick& t, u32 target) {
    if (!living(target)) return false;
    entity_event(t.row, 4);
    make_sound(t.row, gen::sound::kEntityHoglinAttack);
    const bool baby = Behaviors::is_baby(*this, t.row);
    if (!baby) {
        if (ents_.type[target] == entity_type::kPiglin && Behaviors::piglins_outnumber(*this, t.row, *t.brain, *t.def)) {
            Behaviors::hoglin_avoids(*this, *t.brain, *t.def, Behaviors::remember(*this, target));
            Behaviors::tell_hoglins_to_retreat(*this, *t.brain, *t.def, target);
        } else {
            Behaviors::tell_hoglins_to_attack(*this, *t.brain, *t.def, target);
        }
    }
    return hoglin_hurt_and_throw(t, target, baby);
}

// Hoglin.hurtServer, behind LivingEntity's, of a hit that came through and that something alive is behind:
// HoglinAi.wasHurtBy. It is passive no more and breeds no more; a young one flees; a grown one is after them, and so is
// every grown one it sees (maybeRetaliate) - not a piglin's while it flees, not another hoglin's, not one much further off
// than whom it is after already, not one it may not attack (Sensor.isEntityAttackable).
void Game::hoglin_hurt(u32 row, const DamageSource& source) {
    const u32 slot = ents_.slot[row];
    ai::Mind* mind = mind_of(slot);
    ai::Brain* b = mind ? brain_of(*mind) : nullptr;
    if (!b || source.cause == entity::kNoEntity) return;
    const u32 attacker = ents_.by_slot(source.cause);
    if (attacker == kNone || !living(attacker)) return;
    const ai::BrainDef& d = brain_def(b->def);
    ai::erase_memory(*b, d, mobs::kMemoryPacified);
    ai::erase_memory(*b, d, mobs::kMemoryBreedTarget);
    if (Behaviors::is_baby(*this, row)) return Behaviors::hoglin_retreats(*this, row, *b, d, attacker);
    const u32 type = ents_.type[attacker];
    if (ai::is_active(*b, mobs::kActivityAvoid) && type == entity_type::kPiglin) return;
    if (type == entity_type::kHoglin || Behaviors::much_further_than_target(*this, row, *b, d, attacker)) return;
    MobTick t = tick_of(slot, row, *mind, kind_of(slot, row));
    if (!Behaviors::attackable(t, attacker)) return;
    Behaviors::hoglin_attacks(*b, d, ents_.handle(attacker));
    Behaviors::tell_hoglins_to_attack(*this, *b, d, attacker);
}

// ---------------------------------------------------------------------------- how old it is, and its tag

// Hoglin.ageBoundaryReached (it does not ask AgeableMob's): what it hits for goes with its age - and what it is worth,
// which is asked as it dies (Game::experience_reward).
void Game::hoglin_age_changed(u32 row, bool baby) {
    change_attribute(row, attr::kAttackDamage, [baby](entity::Attributes& at, u32 s) {
        at.set_base(s, attr::kAttackDamage, baby ? kBabyDamage : kGrownDamage);
    });
}

// Hoglin.readAdditionalSaveData, of what is kept behind its mind (IsImmuneToZombification is Cold::monster's).
void Game::hoglin_loaded(u32 row, i32 time_in_overworld, bool cannot_be_hunted) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassHoglin)) return;
    HoglinOwn& h = own<HoglinOwn>(*m, mobs::kClassHoglin);
    h.time_in_overworld = time_in_overworld, h.cannot_be_hunted = cannot_be_hunted;
}

// Hoglin.addAdditionalSaveData. `all`: every key, as `/data get` shows them; else what is not as it is made.
void Game::write_hoglin_tag(u32 row, nbt::Writer& w, bool all) const {
    if (ents_.type[row] != entity_type::kHoglin) return;
    const ai::Mind* m = mind_of(ents_.slot[row]);
    const HoglinOwn h = m ? own<HoglinOwn>(*m, mobs::kClassHoglin) : HoglinOwn{};
    const bool immune = ents_.monster(row, cold::kImmuneToZombification);
    if (all || immune) w.put_byte("IsImmuneToZombification", immune ? 1 : 0);
    if (all || h.time_in_overworld != 0) w.put_int("TimeInOverworld", h.time_in_overworld);
    if (all || h.cannot_be_hunted) w.put_byte("CannotBeHunted", h.cannot_be_hunted ? 1 : 0);
}

}  // namespace server
