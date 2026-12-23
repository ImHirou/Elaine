// SPDX-License-Identifier: GPL-3.0-or-later
// The iron golem (net.minecraft.world.entity.animal.golem.IronGolem, 26.3): what is its class's own beside the goals
// (gen_mobs.PORTED_MOBS has those; MoveTowardsTargetGoal is goals_attack.cpp's, its strolls goals_idle.cpp's), each
// function named for the method it follows:
//   IronGolem.doHurtTarget                 a blow of half its damage and a draw below the whole, that throws up
//   IronGolem.hurtServer                   heard to crack as its health falls below a quarter, a half, three quarters
//   IronGolem.mobInteract                  an iron ingot mends it by 25
//   IronGolem.doPush                       what is an Enemy and no creeper, pushed, it may take for its target
//   IronGolem.aiStep                       its anger (NeutralMob.updatePersistentAnger: mob_enderman.cpp)
//   IronGolem.canAttack                    never a creeper - nor a player, if a player built it (Game::can_attack)
//   IronGolem.set/isPlayerCreated          DATA_FLAGS_ID's bit 1, and "PlayerCreated"
//   DefendVillageTargetGoal                it is after a player of whom a villager about it thinks badly
//   OfferFlowerGoal                        by day, now and then, it holds a poppy out to one beside it: a copper golem keeps it
// It does not drown (decreaseAirSupply gives back what it is given: gen_damage's kKeepsAir, Game::breathe).
// Its two strolls, back to its village and about in it, are goals_idle.cpp's.
// What is NOT here: of a player it hears what a villager made of the blows it took itself, and of nobody whom one saw kill
// another.
#include <algorithm>

#include "server/mobs/goals.hpp"

#include "ai/control.hpp"
#include "base/among.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace cold = entity::cold;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;

namespace {

constexpr u32 kNone = entity::kNone;

// Crackiness.GOLEM.byFraction(getHealth() / getMaxHealth()): "new Crackiness(0.75f, 0.5f, 0.25f)" - under a quarter
// HIGH (3), under a half MEDIUM, under three quarters LOW, else NONE (0). ("fcmpg; ifge" at each: a NaN takes every
// jump, and is NONE.)
u8 crackiness(float fraction) {
    if (fraction < 0.25f) return 3;
    if (fraction < 0.5f) return 2;
    if (fraction < 0.75f) return 1;
    return 0;
}

struct OfferFlowerState {
    u64 entity;  // entity: whom it holds the poppy out to (an entity handle)
    i32 tick;    // tick: how many looks of its selector are left of the offer
};
// getGolemBoundingBox: "golem.getBoundingBox().inflate(6.0, 2.0, 6.0)"
world::Aabb about(const Game::MobTick& t) {
    world::Aabb area = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
    area.min[0] -= 6.0, area.max[0] += 6.0, area.min[1] -= 2.0, area.max[1] += 2.0, area.min[2] -= 6.0, area.max[2] += 6.0;
    return area;
}

}  // namespace

const u16 Goals::kOfferFlowerState = sizeof(OfferFlowerState);

// IronGolem.doHurtTarget(level, target): "attackAnimationTick = 10" (no server reads it), "broadcastEntityEvent(this,
// 4)"; "(int) attackDamage > 0 ? attackDamage / 2 + (float) random.nextInt((int) attackDamage) : attackDamage", as a
// mob's attack. A blow that came through throws the target up by "0.4000000059604645 * Math.max(0, 1 -
// knockbackResistance)" more than it already goes - nothing sideways but what the hit itself did - and sets off what
// enchantments do about a hit. Heard whether or not it came through. True: it did.
bool Game::iron_golem_attack(MobTick& t, u32 target) {
    const u32 slot = t.slot;
    const entity::Handle victim = ents_.handle(target);
    entity_event(t.row, 4);
    const float attack = static_cast<float>(ents_.attrs.value(slot, attr::kAttackDamage));
    const i32 whole = static_cast<i32>(attack);  // (an attribute is within its range: no cast overflows)
    const float damage = whole > 0 ? attack / 2.0f + static_cast<float>(random_int(static_cast<u32>(whole))) : attack;
    DamageSource source;
    source.type = dmg::kMobAttack;
    source.cause = source.direct = slot;
    const ItemStack weapon = equipment(t.row, item::equip::kMainhand);  // (DamageSource.getWeaponItem: what it holds)
    const bool was_hurt = hurt(target, source, damage);
    if (UNLIKELY((t.row = ents_.by_slot(slot)) == kNone)) return was_hurt;
    if (was_hurt) {
        if ((target = ents_.resolve(victim)) != kNone) {
            // "target instanceof LivingEntity ? getAttributeValue(KNOCKBACK_RESISTANCE) : 0"
            const double resists = living(target) ? ents_.attrs.value(ents_.slot[target], attr::kKnockbackResistance) : 0.0;
            add_delta_movement(target, 0.0, 0.4000000059604645 * std::max(0.0, 1.0 - resists), 0.0);
        }
        post_attack_effects(victim, source, &weapon);  // EnchantmentHelper.doPostAttackEffects
        if (UNLIKELY((t.row = ents_.by_slot(slot)) == kNone)) return true;
    }
    mob_play_sound(t.row, gen::sound::kEntityIronGolemAttack, 1.0f, 1.0f);  // "playSound(IRON_GOLEM_ATTACK, 1.0f, 1.0f)"
    return was_hurt;
}

// IronGolem.hurtServer: LivingEntity's - and of a hit that came through and left it cracked otherwise than before,
// "playSound(SoundEvents.IRON_GOLEM_DAMAGE, 1.0f, 1.0f)".
bool Game::iron_golem_hurt(u32 row, const DamageSource& source, float damage) {
    const entity::Handle self = ents_.handle(row);
    const u8 before = crackiness(health(row) / max_health(row));
    if (!hurt_living(row, source, damage)) return false;
    if ((row = ents_.resolve(self)) == kNone) return true;
    if (crackiness(health(row) / max_health(row)) != before) mob_play_sound(row, gen::sound::kEntityIronGolemDamage, 1.0f, 1.0f);
    return true;
}

// IronGolem.mobInteract: an iron ingot heals it by 25 ("heal(25.0f)"); one that has all its health takes none ("if
// (getHealth() == healthBefore) return PASS"). Mended, it is heard - "1.0f + (random.nextFloat() - random.nextFloat())
// * 0.2f" high - and the ingot is used up ("itemStack.consume(1, player)"). Anything else: Mob's, nothing.
Game::Used Game::iron_golem_interact(u32 pi, u32 row, u32 hand, const ItemStack& held) {
    if (held.empty() || held.item() != gen::item::kIronIngot) return Used::kPass;
    const float before = health(row);
    heal(row, 25.0f);
    if (health(row) == before) return Used::kPass;
    const float first = random_float();  // (Java's operands are taken left to right)
    const float pitch = 1.0f + (first - random_float()) * 0.2f;
    mob_play_sound(row, gen::sound::kEntityIronGolemRepair, 1.0f, pitch);
    consume(pi, hand);
    return Used::kSuccess;
}

// IronGolem.doPush(entity), of each it pushes (LivingEntity.pushEntities): "if (entity instanceof Enemy && !(entity
// instanceof Creeper) && getRandom().nextInt(20) == 0) setTarget((LivingEntity) entity)" - before Entity's push.
void Game::iron_golem_pushes(u32 row, u32 other) {
    const unsigned short type = ents_.type[other];
    if (!std::binary_search(std::begin(mobs::kGolemPushes), std::end(mobs::kGolemPushes), type)) return;
    if (random_int(20) != 0) return;
    if (ai::Mind* m = mind_of(ents_.slot[row])) set_target(row, *m, other);
}

// IronGolem.setPlayerCreated: the bit 1 of DATA_FLAGS_ID.
void Game::set_player_created(u32 row, bool created) {
    ents_.set_monster(row, cold::kPlayerCreated, created, ed::iron_golem::kFlags);
}

// IronGolem.addAdditionalSaveData: "putBoolean("PlayerCreated", isPlayerCreated())" - in a chunk only when it is (read
// back without it, it is not: getBooleanOr("PlayerCreated", false)) -, then NeutralMob's anger.
void Game::write_iron_golem_tag(u32 row, nbt::Writer& w, bool all) const {
    if (ents_.type[row] != entity_type::kIronGolem) return;
    const bool created = player_created(row);
    if (all || created) w.put_byte("PlayerCreated", created ? 1 : 0);
    if (const ai::Mind* m = mind_of(ents_.slot[row])) write_anger_tag(*m, w, all);
}

// ---------------------------------------------------------------------------- DefendVillageTargetGoal

namespace {

// DefendVillageTargetGoal.potentialTarget is an object: who died and came back is another. (Which life a player is in is told by
// when it came back last.)
i32 life_of(u64 came_back) { return static_cast<i32>(came_back); }

}  // namespace

// canUse: of the villagers whose boxes touch its own grown by 10, 8 and 10, and of the players that stand in that box - either
// whom it could fight, and in sight ("TargetingConditions.forCombat().range(64.0)") -, a player of whom one of those villagers
// thinks a hundred worse than nothing: the last such pair of all. `potentialTarget` is set to nobody nowhere: once there was
// one, this says yes for good, unless that one is a spectator or creative now - wherever they are, and dead or gone too: then
// it is after nobody, and yet no goal behind this one gets its turn.
bool Goals::defend_village_can_use(T& t, const Row&, void* state) {
    static constexpr unsigned short kVillagers[] = {entity_type::kVillager};
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    world::Aabb area = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
    area.min[0] -= 10.0, area.max[0] += 10.0, area.min[1] -= 8.0, area.max[1] += 8.0, area.min[2] -= 10.0, area.max[2] += 10.0;
    const std::span<const u32> near = g.players_near(chunk_of(t.self.x), chunk_of(t.self.z)).players;
    const auto in_it = [&](u32 pi) {  // AABB.contains
        const double at[3] = {g.ents_.x[pi], g.ents_.y[pi], g.ents_.z[pi]};
        for (u32 a = 0; a < 3; ++a)
            if (!(at[a] >= area.min[a] && at[a] < area.max[a])) return false;
        return true;
    };
    // (Nobody here: no villager is asked. And what it has heard before whether it is seen, which costs more and draws nothing.)
    if (std::any_of(near.begin(), near.end(), in_it)) {
        Game::Targeting how;
        how.combat = true, how.range = 64.0;
        u32 foe = kNone;
        g.nearest_of(t, kVillagers, area, how, t.self.x, t.self.y, t.self.z, [&](u32 villager) {
            for (const u32 pi : near)
                if (in_it(pi) && g.villager_reputation(villager, g.ents_.uuid[pi]) <= -100 && g.can_target(t, villager, how) &&
                    g.can_target(t, pi, how))
                    foe = pi;
            return false;
        });
        if (foe != kNone) s.target = g.ents_.handle(foe), s.timestamp = life_of(g.players_[foe].back_tick);
    }
    if (!s.target) return false;
    const u32 at = g.ents_.resolve(s.target);
    if (at == kNone || life_of(g.players_[at].back_tick) != s.timestamp) return true;
    return !g.players_[at].spectator() && !g.players_[at].instabuild();
}

// start: "golem.setTarget(potentialTarget)", and TargetGoal's.
void Goals::defend_village_start(T& t, const Row&, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    u32 at = g.ents_.resolve(s.target);
    if (at != kNone && life_of(g.players_[at].back_tick) != s.timestamp) at = kNone;
    g.set_target(t.row, t.mind, at);
    s.unseen_ticks = 0;
}

// ---------------------------------------------------------------------------- OfferFlowerGoal

// canUse: "golem.level().isBrightOutside()", "golem.getRandom().nextInt(8000) == 0", and the nearest of
// #candidate_for_iron_golem_gift - a villager, a copper golem - whose box touches its own grown by 6, 2 and 6
// ("getNearestEntity(EntityTypeTags.CANDIDATE_FOR_IRON_GOLEM_GIFT, TargetingConditions.forNonCombat().range(6.0), golem,
// getX(), getY(), getZ(), getGolemBoundingBox())": in sight, within six of where it stands).
bool Goals::offer_flower_can_use(T& t, const Row& row, void* state) {
    OfferFlowerState& s = *static_cast<OfferFlowerState*>(state);
    Game& g = t.g;
    if (!g.bright_outside()) return false;
    if (t.next_int(8000) != 0) return false;
    const world::Aabb area = about(t);
    Game::Targeting how;
    how.range = 6.0;
    const u32 found = g.nearest_of(t, {mobs::kTypes + row.types, row.type_count}, area, how, t.self.x, t.self.y, t.self.z,
                                   [](u32) { return true; });
    s.entity = found == kNone ? 0 : g.ents_.handle(found);
    return found != kNone;
}

bool Goals::offer_flower_can_continue(T&, const Row&, void* state) { return static_cast<OfferFlowerState*>(state)->tick > 0; }

// start: "tick = adjustedTickDelay(400)"; IronGolem.offerFlower(true) - "offerFlowerTick = 400" (no server reads it),
// "broadcastEntityEvent(this, 11)": a client puts the poppy in its hand.
void Goals::offer_flower_start(T& t, const Row&, void* state) {
    static_cast<OfferFlowerState*>(state)->tick = ai::adjusted_tick_delay(400, false);
    t.g.entity_event(t.row, 11);
}

// stop: offerFlower(false) - "broadcastEntityEvent(this, 34)": it takes the poppy back -, and "entity = null". One that was not
// stopped before its time gives it to whom it held it out to, if that is a mob that takes one (#accepts_iron_golem_gift: a copper
// golem), wears none and is still about it: on its antenna ("setItemSlot(CopperGolem.EQUIPMENT_SLOT_ANTENNA,
// OFFER_ITEM.getDefaultInstance())"), where it stays till it is shorn or dies ("setGuaranteedDrop").
void Goals::offer_flower_stop(T& t, const Row&, void* state) {
    OfferFlowerState& s = *static_cast<OfferFlowerState*>(state);
    Game& g = t.g;
    g.entity_event(t.row, 34);
    const u32 to = s.tick == 0 && s.entity ? g.ents_.resolve(s.entity) : kNone;
    s.entity = 0;
    if (to == kNone || !base::among(mobs::copper_golem::kTakesPoppy, static_cast<unsigned short>(g.ents_.type[to]))) return;
    constexpr u32 kAntenna = item::equip::kSaddle;
    if (!g.equipment(to, kAntenna).empty() || !world::intersects(about(t), g.box_of(to))) return;
    g.equip_in_world(to, kAntenna, item::ItemStack(gen::item::kPoppy, 1));  // OFFER_ITEM
    g.ents_.make_cold(to).drop_chance[kAntenna] = 2.0f;                     // DropChances.PRESERVE_ITEM_DROP_CHANCE
}

// tick: "golem.getLookControl().setLookAt(entity, 30.0f, 30.0f)" - at its eyes (LookControl.getWantedY of what lives) -,
// and "--tick".
void Goals::offer_flower_tick(T& t, const Row&, void* state) {
    OfferFlowerState& s = *static_cast<OfferFlowerState*>(state);
    Game& g = t.g;
    if (const u32 at = s.entity ? g.ents_.resolve(s.entity) : kNone; at != kNone)
        ai::set_look_at(t.mind, g.ents_.x[at], g.ents_.y[at] + static_cast<double>(g.size_of(at).eyes), g.ents_.z[at], 30.0f,
                        30.0f);
    --s.tick;
}

}  // namespace server
