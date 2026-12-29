// SPDX-License-Identifier: GPL-3.0-or-later
// The trident: held up, and let go of after ten ticks or more it is thrown - or, with riptide, takes along whoever holds it.
// Ports of (26.3) TridentItem (use, releaseUsing), ThrownTrident (tick, onHitEntity, isAcceptibleReturnOwner), and what follows
// of an enchantment of one: EnchantmentHelper.onHitBlock (channeling, HIT_BLOCK), LivingEntity.checkAutoSpinAttack and
// Player.startAutoSpinAttack (riptide).
//
// One that flies is an arrow like any other - AbstractArrow: how it flies, stays in a block, is picked up again and kept is
// server/entities/projectiles.cpp's -, with this of its own:
//   * it hits one entity, once (dealtDamage), for eight points and what impaling adds, and drops where it hit; one that lay in
//     the ground hits nobody any more either;
//   * water hardly slows it (phys::Arrow::water_inertia);
//   * with loyalty it comes back to whoever threw it, through everything (AbstractArrow.setNoPhysics), once it has hit; it lies
//     there for good where there is nobody to come back to (phys::Arrow::stays), and falls as an item where that one is dead;
//   * with channeling, in a thunderstorm and under the open sky, whom it hits - or the lightning rod it hits - is struck by
//     lightning (the bolt: server/lightning.cpp);
//   * it is there for its owner alone (Game::pick_up_arrows).
//
// The numbers are the enchantments' own, out of their files (tools/mcgen/gen_combat.py; item/ammo.hpp). A drowned throws one too
// (server/mobs/mob_drowned.cpp), and keeps it.
#include <cmath>

#include "item/ammo.hpp"
#include "item/combat.hpp"
#include "item/tool.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_COMBAT_HPP
#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace combat = proto::gen::combat;
namespace dmg = proto::gen::damage;
namespace entity_type = proto::gen::entity_type;
namespace equip = item::equip;
namespace gp = proto::gen::physics;
namespace shot = entity::shot;

namespace {

constexpr i32 kThrowThreshold = 10;                   // TridentItem.THROW_THRESHOLD_TIME
constexpr float kShootPower = 2.5f;                   // TridentItem.PROJECTILE_SHOOT_POWER
constexpr float kDamage = 8.0f;                       // TridentItem.BASE_DAMAGE, and what ThrownTrident.onHitEntity begins with
constexpr i32 kSpinTicks = 20;                        // "player.startAutoSpinAttack(20, 8.0f, itemStack)"
constexpr double kOffTheGround = 1.1999999284744263;  // "player.move(MoverType.SELF, new Vec3(0.0, 1.1999999284744263, 0.0))"
constexpr double kFallsOff[3] = {0.02, 0.2, 0.02};    // ThrownTrident.onHitEntity: what is left of its speed, an axis each

// The one kind of strike there is: the attacker's stack, on whom it hit (gen_combat.py lets no other through unseen).
static_assert([] {
    for (const combat::Strike& e : combat::kStrikes)
        if (e.enchanted != combat::kTargetAttacker || e.affected != combat::kTargetVictim) return false;
    return true;
}());

bool of_types(u32 set, u32 type) { return ((combat::kTypeSets[set][type >> 6] >> (type & 63)) & 1) != 0; }

}  // namespace

// ---------------------------------------------------------------------------- in the hand

// TridentItem.use: held up for as long as the button is down - but one that the next use would break, or that riptide would take
// nowhere, is not (FAIL).
Game::Used Game::use_trident(u32 pi, const ItemStack& held, u32 hand) {
    if (item::next_damage_breaks(held)) return Used::kFail;
    if (Enchants::spin_strength(*this, held, pi) > 0.0f && !in_water_or_rain(pi)) return Used::kFail;
    start_using(pi, hand, kWeaponUse);
    return Used::kConsume;
}

// TridentItem.releaseUsing: held up for `held_for` ticks. It is a use worn (never to its end: ItemStack.hurtWithoutBreaking), and
// then flies as it is - one of the stack, or a copy of it that only who has everything picks up again - or takes its holder
// along. False: neither.
bool Game::release_trident(u32 pi, u32 hand, i32 held_for) {
    if (held_for < kThrowThreshold) return false;
    Player& p = players_[pi];
    Inventory& inv = p.menu.inv;
    const u32 at = hand == 0 ? static_cast<u32>(inv.selected) : static_cast<u32>(inv::kOffhand);
    const float strength = Enchants::spin_strength(*this, inv.items[at], pi);
    if (strength > 0.0f && (!in_water_or_rain(pi) || is_passenger(pi))) return false;
    if (item::next_damage_breaks(inv.items[at])) return false;
    const bool thrown = !(strength > 0.0f);  // ("if (riptideStrength == 0.0f) ... else if (riptideStrength > 0.0f)")
    if (UNLIKELY(thrown && ents_.full())) return false;
    if (UNLIKELY(!may_use(pi, inv.items[at]))) return false;  // (it is made anew, as worn as it is now)
    const u32 sound = Enchants::trident_sound(*this, inv.items[at]);
    award_stat(pi, stat::used(inv.items[at].item()));
    if (const ItemStack& stack = inv.items[at]; stack.damageable() && !p.instabuild()) {
        // hurtWithoutBreaking
        if (const i32 worn = Enchants::wear(*this, stack, 1, pi); worn != 0) {
            const i32 now = std::min(java_add(item::damage_value(stack), worn), item::max_damage(stack) - 1);
            Criteria::item_durability_changed(*this, pi, stack, now);
            wear_to(pi, hand == 0 ? equip::kMainhand : equip::kOffhand, now);
        }
    }
    if (thrown) {
        const ItemStack stack = inv.items[at].with_count(1);  // "itemStack.consumeAndReturn(1, player)"
        consume(pi, hand);
        const u32 slot = shoot_from(entity_type::kTrident, pi, stack, 0.0f, kShootPower, 1.0f);
        const u32 row = ents_.by_slot(slot);
        name_after_stack(row, stack);
        // AbstractArrow's constructor and setOwner, then "if (player.hasInfiniteMaterials()) trident.pickup = CREATIVE_ONLY".
        shots_[slot].pickup = p.instabuild() || item::intangible(stack) ? kPickupCreativeOnly : kPickupAllowed;
        ents_.set_trident(row, ents_.trident_loyalty(row), item::shines(stack));
        spawned_of(slot, stack, Enchants::kNowhere);
        entity_sound(slot, sound, cb::Sound::kSourcePlayers, 1.0f, 1.0f);
        return true;
    }
    double thrust[3];
    phys::riptide(ents_.pitch[pi], ents_.yaw[pi], strength, thrust);
    push(pi, thrust[0], thrust[1], thrust[2]);
    // Player.startAutoSpinAttack.
    p.spin = {kSpinTicks, kDamage, static_cast<u8>(at)};
    if (UNLIKELY(p.shouldered)) empty_shoulders(pi);
    ents_.set_living_flags(pi, static_cast<u8>(ents_.living_flags[pi] | entity::living_flag::kSpinAttack));
    if (p.own.on_ground) {
        phys::Movement leg{{ents_.x[pi], ents_.y[pi], ents_.z[pi]}, {}, true, false};
        move_entity(pi, 0.0, kOffTheGround, 0.0, false);
        leg.to[0] = ents_.x[pi], leg.to[1] = ents_.y[pi], leg.to[2] = ents_.z[pi];
        if (p.leg_count < phys::kPlayerLegs) p.legs[p.leg_count++] = leg;  // (Entity.move: movementThisTick)
    }
    entity_sound(ents_.slot[pi], sound, cb::Sound::kSourcePlayers, 1.0f, 1.0f);
    return true;
}

// ---------------------------------------------------------------------------- it takes its holder along

// LivingEntity.getWeaponItem, of a player (Player.getWeaponItem): what it holds - and while a trident takes it along, that one.
// (Vanilla has that stack itself, wherever it goes; here it is what lies in its place.)
const ItemStack& Game::weapon_item(u32 pi) const {
    static const ItemStack kGone;
    const Player& p = players_[pi];
    if (LIKELY(!spinning(pi))) return p.menu.inv.selected_item();
    const ItemStack& with = p.menu.inv.items[p.spin.at];
    return !with.empty() && with.info().kind == gen::item_kind::kTrident ? with : kGone;
}

// ...LivingEntity.getWeaponItem: "getMainHandItem()"; AbstractArrow's: what it was shot with; ThrownTrident's, and of a ball that
// is thrown (ThrowableBallProjectile): itself; nothing, of anything else.
const ItemStack& Game::weapon_of(u32 row) const {
    static const ItemStack kNothing;
    if (row < players_.size()) return weapon_item(row);
    if (living(row)) return equipment(row, equip::kMainhand);
    const u32 slot = ents_.slot[row];
    if (!is_shot(slot)) return kNothing;
    const u32 kind = shots_[slot].kind;
    if (kind == kShotTrident || kind == kShotSnowball || kind == kShotIceBall) return ents_.item[row];
    return arrow_kind(kind) ? shots_[slot].weapon : kNothing;
}

// ItemStack.hurtAndBreak(amount, attacker, MAINHAND), of that one: it may lie in no hand by now - and wears, breaks and is told
// of as if it did (Game::wear, wear_to).
void Game::wear_weapon_item(u32 pi, i32 amount) {
    Player& p = players_[pi];
    Inventory& inv = p.menu.inv;
    if (LIKELY(!spinning(pi)) || p.spin.at == inv.selected) return wear(pi, equip::kMainhand, amount);
    if (p.spin.at == inv::kOffhand) return wear(pi, equip::kOffhand, amount);
    ItemStack& stack = inv.items[p.spin.at];
    if (weapon_item(pi).empty() || !stack.damageable() || p.instabuild()) return;
    if (amount > 0) amount = Enchants::wear(*this, stack, amount, pi);
    if (amount == 0) return;
    const i32 now = java_add(item::damage_value(stack), amount), most = item::max_damage(stack);
    Criteria::item_durability_changed(*this, pi, stack, now);
    if (now >= most) {
        const u32 broken = stack.item();
        stack.shrink(1);
        item_broke(pi, equip::kMainhand, broken);
    } else {
        stack = item::with_damage(stack, std::max(now, 0));
    }
    touch_inventory(pi);
}

// LivingEntity.aiStep, behind its travel: "if (autoSpinAttackTicks > 0) { --autoSpinAttackTicks;
// checkAutoSpinAttack(beforeTravelBox, getBoundingBox()) }": whom its way touches is hit (Player.doAutoAttackOnTouch: attack),
// the first of them, and that is its end - it is thrown back by a fifth -, as is a wall in its way where nobody was. (Its way is
// that of its body here, which begins where its client says it is: phys::OwnWay. Who is first is the grids' order, where vanilla
// has its entity sections'.)
void Game::tick_spin(u32 pi) {
    Player& p = players_[pi];
    if (p.spin.ticks > 0) {
        --p.spin.ticks;
        const PoseSize size = pose_size(ents_.pose[pi]);
        world::Aabb way = world::entity_box(ents_.x[pi], ents_.y[pi], ents_.z[pi], size.width, size.height);
        const world::Aabb after = world::entity_box(p.own.at[0], p.own.at[1], p.own.at[2], size.width, size.height);
        for (u32 a = 0; a < 3; ++a)
            way.min[a] = std::min(way.min[a], after.min[a]), way.max[a] = std::max(way.max[a], after.max[a]);
        entities_in(way, spin_rows_);
        std::erase(spin_rows_, pi);
        if (spin_rows_.empty()) {
            if (p.own.beside) p.spin.ticks = 0;
        } else {
            for (const u32 row : spin_rows_) {
                if (!living(row)) continue;
                attack(pi, row);
                p.spin.ticks = 0;
                ents_.vx[pi] = ents_.vx[pi] * -0.2, ents_.vy[pi] = ents_.vy[pi] * -0.2, ents_.vz[pi] = ents_.vz[pi] * -0.2;
                break;
            }
        }
    }
    if (p.spin.ticks > 0) return;
    ents_.set_living_flags(pi, static_cast<u8>(ents_.living_flags[pi] & ~entity::living_flag::kSpinAttack));
    p.spin = {};
}

// ---------------------------------------------------------------------------- in the air

// ThrownTrident.tick, before AbstractArrow's: one that has lain in the ground for more than four ticks has done its damage; one
// with loyalty that has is drawn back to its owner - whom it finds through every wall, heard as it sets out -, but where that one
// is dead or a spectator it falls as the item it is, if it may be taken. Nobody's - whose owner is in no level - lies where it
// is, and one that was on its way flies on as it was.
//
// NOT vanilla's: so does one whose owner is in another dimension. There "getOwner()" finds it (Level.getEntityInAnyDimension),
// and the trident flies towards the coordinates its owner has in that other level; here no game knows where another's players are
// (Roster), and it waits.
void Game::tick_trident(u32 slot, u32 row) {
    Shot& s = shots_[slot];
    phys::Body& body = movers_[slot].body;
    if (s.arrow.in_ground_time > 4) s.dealt_damage = true;
    const i32 loyalty = ents_.trident_loyalty(row);
    s.arrow.stays = loyalty > 0 && s.pickup == kPickupAllowed;  // tickDespawn: "if (pickup != ALLOWED || loyalty <= 0)"
    if (LIKELY(loyalty <= 0) || !(s.dealt_damage || body.no_physics)) return tick_arrow(slot, row);
    const u32 owner = shot_owner(slot);
    if (owner == kNone) return tick_arrow(slot, row);
    const bool player = owner < players_.size();
    phys::Motion m = motion_of(row);
    if (!alive(owner) || (player && players_[owner].spectator())) {  // !isAcceptibleReturnOwner()
        ItemStack stack = s.pickup == kPickupAllowed ? ents_.item[row] : ItemStack{};
        remove_shot(slot);
        if (!stack.empty())
            spawn_at_location(std::move(stack), m.pos[0], m.pos[1] + static_cast<double>(0.1f), m.pos[2]);  // spawnAtLocation
        return;
    }
    const PoseSize size = size_of(owner);
    const double eye[3] = {ents_.x[owner], player ? eye_y(owner) : ents_.y[owner] + static_cast<double>(size.eyes),
                           ents_.z[owner]};
    if (!player) {
        // "position().distanceTo(currentOwner.getEyePosition()) < (double) currentOwner.getBbWidth() + 1.0": nobody else takes
        // it.
        const double dx = eye[0] - m.pos[0], dy = eye[1] - m.pos[1], dz = eye[2] - m.pos[2];
        if (std::sqrt(dx * dx + dy * dy + dz * dz) < static_cast<double>(size.width) + 1.0) return remove_shot(slot);
    }
    body.no_physics = true;
    ents_.set_arrow_flag(row, shot::kNoPhysics, true);
    phys::trident_drawn(m, eye, loyalty);
    ents_.y[row] = m.pos[1];
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    if (!s.returned) {
        s.returned = true;
        const entity::Cold* cold = ents_.cold(row);
        if (!(cold && (cold->bits & entity::cold::kSilent)))
            play_sound(gen::sound::kItemTridentReturn, gp::kEntity[entity_type::kTrident].sound_source, m.pos[0], m.pos[1],
                       m.pos[2], 10.0f, 1.0f);
    }
    tick_arrow(slot, row);
}

// ---------------------------------------------------------------------------- what it hit

// ThrownTrident.onHitEntity: eight points, and what its enchantments add (impaling) - by who threw it, or by itself -, and what
// they do to whom it hurt (fire aspect: post_attack_effects; channeling). It has hit then, whether or not that did anything, and
// falls down before it - but through an enderman, who was not there any more.
bool Game::trident_hit_entity(u32 slot, entity::Handle target, const double[3]) {
    u32 row = ents_.by_slot(slot);
    const u32 victim = ents_.resolve(target);
    const u32 part = shots_[slot].met_part, owner = shot_owner(slot);
    const ItemStack weapon = ents_.item[row];  // getWeaponItem: "getPickupItemStackOrigin()" (a copy: a hit may move the rows)
    entity::DamageSource source;
    source.type = dmg::kTrident;
    source.direct = slot;
    source.cause = owner == kNone ? slot : ents_.slot[owner];  // "damageSources().trident(this, owner == null ? this : owner)"
    const item::Hit who{ents_.type[victim], owner == kNone ? ents_.type[row] : ents_.type[owner], ents_.type[row]};
    const float damage = Enchants::damage(*this, weapon, who, victim, source, kDamage);
    shots_[slot].dealt_damage = true;
    // Where lightning would strike it - "victim.position()", which what the hit removed (an armor stand, an end crystal) still
    // has: so it is asked before the hit, and again of what is there behind it -, and as what that is heard. (A part of a dragon
    // is an entity of its own: Entity.getSoundSource, NEUTRAL, and never silent.)
    double at[3];
    const auto look = [&](u32 of) {
        at[0] = ents_.x[of], at[1] = ents_.y[of], at[2] = ents_.z[of];
        if (LIKELY(part == kNone)) return;
        const world::Aabb box = dragon_part_box(of, part);
        at[0] = (box.min[0] + box.max[0]) / 2.0, at[1] = box.min[1], at[2] = (box.min[2] + box.max[2]) / 2.0;
    };
    look(victim);
    const u32 heard_as = part == kNone ? sound_source(victim) : u32{cb::Sound::kSourceNeutral};
    const entity::Cold* const its = ents_.cold(victim);
    const bool silent = part == kNone && its && (its->bits & entity::cold::kSilent);
    const bool hurt = hurt_part(victim, part, source, damage);
    if (hurt) {
        // (Of what is done to a part of a dragon one thing alone is seen: the lightning that strikes it.)
        post_attack_effects(target, source, &weapon, Enchants::kShotItem, part);
        if (const u32 now = ents_.resolve(target); now != kNone) look(now);
        if (!beside(combat::kDoesPostAttack)) channeling_strikes(weapon, slot, source.cause, at, heard_as, silent);
        // "if (entity instanceof LivingEntity mob) { doKnockback(mob, damageSource); doPostHurtEffects(mob); }"
        if (const u32 now = ents_.resolve(target); part == kNone && now != kNone && is_shot(slot) && living(now))
            shot_knocks(slot, now, shot_owner(slot), source);
    }
    if (!is_shot(slot)) return false;
    // "if (entity.projectileReceivesSideEffectsOnHit(wasHurt))": of all there are an enderman alone says no, of a hit that did
    // nothing.
    if (const u32 now = ents_.resolve(target); !hurt && now != kNone && ents_.type[now] == entity_type::kEnderman) return false;
    row = ents_.by_slot(slot);
    const entity::Cold* cold = ents_.cold(row);
    if (!(cold && (cold->bits & entity::cold::kSilent)))
        play_sound(gen::sound::kItemTridentHit, gp::kEntity[entity_type::kTrident].sound_source, ents_.x[row], ents_.y[row],
                   ents_.z[row], 1.0f, 1.0f);
    deflect_shot(slot, kFallsOff);
    return false;
}

// "hitResult.getBlockPos().clampLocationWithin(hitResult.getLocation())": where what flew met the block, a hundred-thousandth
// inside of it.
void Game::within_block(const world::ClipHit& hit, double (&at)[3]) {
    const i32 cell[3] = {hit.x, hit.y, hit.z};
    for (u32 a = 0; a < 3; ++a) {
        // BlockPos.clampLocationWithin: "Math.clamp(location.x, x + 9.999999747378752E-6, x + 1.0 - 9.999999747378752E-6)", of
        // `x` "(double) getX()"
        const double least = static_cast<double>(cell[a]) + 9.999999747378752e-6,
                     most = static_cast<double>(cell[a]) + 1.0 - 9.999999747378752e-6;
        at[a] = hit.at[a] < least ? least : std::min(hit.at[a], most);
    }
}

// AbstractArrow.hitBlockEnchantmentEffects, ThrownTrident's, of the enchantments of data packs: HIT_BLOCK of what it was shot
// with, or of the trident itself. (The jar's own: trident_hit_block.)
void Game::shot_struck_block(u32 slot, const world::ClipHit& hit) {
    double at[3];
    within_block(hit, at);
    const u32 row = ents_.by_slot(slot);
    const bool trident = shots_[slot].kind == kShotTrident;
    const ItemStack weapon = trident ? ents_.item[row] : shots_[slot].weapon;
    Enchants::hit_block(*this, weapon, trident ? Enchants::kShotItem : Enchants::kShotWeapon, row, shot_owner(slot), at,
                        world_.block(hit.x, hit.y, hit.z));
}

// EnchantmentHelper.onHitBlock, of the block a trident is about to stay in - HIT_BLOCK, of which channeling's is all there is
// without a data pack: lightning in a lightning rod.
void Game::trident_hit_block(u32 slot, const world::ClipHit& hit) {
    const ItemStack& stack = ents_.item[ents_.by_slot(slot)];
    if (LIKELY(!thundering() || beside(combat::kDoesHitBlock)) || !stack.enchanted()) return;
    const u32 block = world::block_of(world_.block(hit.x, hit.y, hit.z));
    if (!((combat::kStruckBlocks[block >> 6] >> (block & 63)) & 1)) return;
    double at[3];
    within_block(hit, at);
    if (!sees_sky({hit.x, hit.y, hit.z})) return;
    const u32 row = ents_.by_slot(slot), owner = shot_owner(slot);
    const entity::Cold* cold = ents_.cold(row);
    const bool silent = cold && (cold->bits & entity::cold::kSilent);
    const u32 source = gp::kEntity[ents_.type[row]].sound_source;
    for (const combat::Strike& e : combat::kBlockStrikes) {
        if (stack.enchantment_level(e.enchantment) == 0 || !of_types(e.types, ents_.type[row])) continue;
        // (SummonEntityEffect: "if (item.owner() instanceof ServerPlayer player) lightningBolt.setCause(player)")
        strike_lightning(at[0], at[1], at[2], owner != kNone && owner < players_.size() ? owner : kNone);
        if (!silent) play_sound(e.sound, source, at[0], at[1], at[2], e.volume, e.pitch);
        return;  // (a row of its own each: there is one)
    }
}

// POST_ATTACK, of the enchantments of `stack` that call lightning down (channeling) on whom it hit, who is `at`: in a
// thunderstorm, under the open sky, by what is of the right type - `direct`, the slot of what hit. `cause`: ...and of whose doing
// it was; what is heard of it is the victim's (`source`, `silent`: Entity.getSoundSource, isSilent).
void Game::channeling_strikes(const ItemStack& stack, u32 direct, u32 cause, const double at[3], u32 source, bool silent) {
    if (LIKELY(!thundering()) || direct == entity::kNoEntity) return;
    const u32 hit_by = ents_.by_slot(direct);
    if (hit_by == kNone) return;
    const u32 type = ents_.type[hit_by];
    for (const combat::Strike& e : combat::kStrikes) {
        if (stack.enchantment_level(e.enchantment) == 0 || !item::enchantment_for_slot(e.enchantment, equip::kMainhand)) continue;
        if (!of_types(e.types, type) || !sees_sky({floor_int(at[0]), floor_int(at[1]), floor_int(at[2])})) continue;
        const u32 by = cause == entity::kNoEntity ? kNone : ents_.by_slot(cause);
        const double x = at[0], y = at[1], z = at[2];
        strike_lightning(x, y, z, by != kNone && by < players_.size() ? by : kNone);
        if (!silent) play_sound(e.sound, source, x, y, z, e.volume, e.pitch);
    }
}

}  // namespace server
