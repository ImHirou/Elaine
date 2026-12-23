// SPDX-License-Identifier: GPL-3.0-or-later
// What a mob uses in a hand: a bow it draws, a crossbow it loads and shoots, a spear it holds out, a potion it drinks. Ports of
// (26.3), each for what is no player:
//   LivingEntity.startUsingItem, stopUsingItem, releaseUsingItem     ->  mob_start_using(), mob_stop_using(), mob_release_using()
//   LivingEntity.updatingUsingItem, updateUsingItem,
//   ItemStack.onUseTick, Item.getUseDuration                         ->  mob_use_tick(), use_duration()
//   LivingEntity.completeUsingItem, Consumable.onConsume,
//   ItemStack.applyAfterUseComponentSideEffects                      ->  mob_finish_using()
//   Monster.getProjectile, CrossbowItem.tryLoadProjectiles           ->  mob_load_crossbow()
//   CrossbowAttackMob.performCrossbowAttack, onCrossbowAttackPerformed  ->  perform_crossbow_attack()
//   Mob.canUseNonMeleeWeapon, BehaviorUtils.isWithinAttackRange      ->  can_use_non_melee(), within_attack_range()
//   LivingEntity.stabAttack, wasRecentlyStabbed, rememberStabbedEntity  ->  mob_stab(), recently_stabbed()
//
// Whoever wants it - a goal, a behaviour - begins and ends it; that it goes on is the mob's tick's (tick_living, and
// think_at_rest of one that stands: one test of the flag it shows). What it uses is kept in its mind (ai::Mind::use_item): the
// item, and not the stack, which is asked for in the hand each time - as vanilla does with every tick of it. What an item does as
// it is used is where a player's is: Game::crossbow_tick (server/items/ranged_weapons.cpp), kinetic_tick (server/entities/
// combat.cpp), use_sound (server/items/eating.cpp).
//
// What is NOT here: a shield (LivingEntity.isBlocking: no goal of any mob holds one up), and what a player's use of an item does
// besides - a brush, a spyglass, a bundle, a horn, a chorus fruit that takes its eater elsewhere: no mob uses one.
#include <algorithm>

#include "item/ammo.hpp"
#include "item/combat.hpp"
#include "item/food.hpp"
#include "phys/mth.hpp"
#include "server/mobs/class_hooks.hpp"

#include PROTO_GEN_COMBAT_HPP
#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_RIDING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace combat = gen::combat;
namespace dmg = gen::damage;
namespace equip = item::equip;
namespace events = gen::game_event;
namespace gp = gen::physics;
namespace item_kind = gen::item_kind;
using entity::living_flag::kOffHand, entity::living_flag::kUsingItem;

namespace {

u32 slot_of(u32 hand) { return hand == 0 ? equip::kMainhand : equip::kOffhand; }
bool is(const ItemStack& stack, u32 kind) { return !stack.empty() && stack.info().kind == kind; }

// Item.getUseDuration: what is eaten or drunk takes its time, and what shoots, is held up or held out an hour of ticks.
i32 use_duration(const ItemStack& stack, i32 weapon) {
    if (is(stack, item_kind::kBow) || is(stack, item_kind::kCrossbow) || is(stack, item_kind::kTrident)) return weapon;
    if (const item::Edible e = item::edible_of(stack); e.consumed()) return static_cast<i32>(e.ticks);
    return item::blocks_of(stack) || item::kinetic_of(stack) ? weapon : 0;
}

}  // namespace

// ---------------------------------------------------------------------------- using it

// LivingEntity.startUsingItem(hand): what it holds there is in use from here on, and has its first tick with the mob's next.
void Game::mob_start_using(u32 row, ai::Mind& m, u32 hand) {
    const u32 at = slot_of(hand);
    const ItemStack& stack = equipment(row, at);
    if (stack.empty() || mob_uses(row)) return;
    m.use_item = static_cast<u16>(stack.item());
    m.use_remaining = use_duration(stack, kWeaponUse);
    m.use_ticks = 0;
    show_used(row, at);  // updatePlayersWithNewEquipment
    ents_.set_living_flags(row, static_cast<u8>((ents_.living_flags[row] & ~kOffHand) | kUsingItem | (hand == 0 ? 0 : kOffHand)));
    use_vibration(row, stack, events::kItemInteractStart);
    forget_stabbed(m);  // "if (useItem.has(KINETIC_WEAPON)) recentKineticEnemies = new Object2LongOpenHashMap<>()"
    if (item::kinetic_of(stack)) ask_known_speeds();
}

// LivingEntity.stopUsingItem. The hand it used stays the one its flags name.
void Game::mob_stop_using(u32 row, ai::Mind& m, bool spent) {
    forget_stabbed(m);
    if (mob_uses(row)) {
        const ItemStack& stack = equipment(row, slot_of((ents_.living_flags[row] & kOffHand) ? 1 : 0));
        ents_.set_living_flags(row, static_cast<u8>(ents_.living_flags[row] & ~kUsingItem));
        // "useItem.causeUseVibration(this, ITEM_INTERACT_FINISH)": of what it used, though the hand may hold something else by
        // now.
        if (!spent && m.use_item != 0)
            use_vibration(row, !stack.empty() && stack.item() == m.use_item ? stack : ItemStack(m.use_item, 1),
                          events::kItemInteractFinish);
    }
    m.use_item = 0;
    m.use_remaining = m.use_ticks = 0;
}

// LivingEntity.releaseUsingItem. What an item does of being let go of (Item.releaseUsing) is a player's of all that a mob uses -
// a bow's and a trident's begin with "if (!(entity instanceof Player player)) return false", and a crossbow's says whether it is
// loaded, which nobody asks - but a crossbow has one tick more of its use (useOnRelease).
void Game::mob_release_using(u32& row, ai::Mind& m) {
    const ItemStack& stack = equipment(row, slot_of((ents_.living_flags[row] & kOffHand) ? 1 : 0));
    if (m.use_item != 0 && is(stack, item_kind::kCrossbow) && stack.item() == m.use_item && mob_uses(row)) mob_use_tick(row, m);
    if (row != kNone) mob_stop_using(row, m);
}

// LivingEntity.updatingUsingItem, of one that uses something: it goes on with it while its hand holds such an item ("ItemStack.
// isSameItem(getItemInHand(getUsedItemHand()), useItem)"), which has its tick of it (ItemStack.onUseTick) - and one fewer left.
// `row`: where the mob is afterwards; false: it is gone.
bool Game::mob_use_tick(u32& row, ai::Mind& m) {
    const u32 slot = ents_.slot[row], hand = (ents_.living_flags[row] & kOffHand) ? 1 : 0;
    const ItemStack& stack = equipment(row, slot_of(hand));
    if (stack.empty() || stack.item() != m.use_item) {
        mob_stop_using(row, m);
        return true;
    }
    const bool crossbow = is(stack, item_kind::kCrossbow);
    if (crossbow) {
        crossbow_tick(row, hand, m.use_ticks);
    } else if (item::kinetic_of(stack)) {
        kinetic_tick(row, stack, hand, m.use_ticks);  // KineticWeapon.damageEntities
        if (UNLIKELY((row = ents_.by_slot(slot)) == kNone)) return false;
        if (UNLIKELY(!mob_uses(row))) return true;  // (it died of whom it touched)
    } else if (!is(stack, item_kind::kBow) && !is(stack, item_kind::kTrident)) {
        // Consumable.shouldEmitParticlesAndSounds: "used > (int) (consumeTicks * 0.21875f) && remaining % 4 == 0"
        if (const item::Edible e = item::edible_of(stack);
            e.consumed() && m.use_ticks > static_cast<i32>(static_cast<float>(e.ticks) * 0.21875f) && m.use_remaining % 4 == 0)
            use_sound(row, e, stack);
    }
    ++m.use_ticks;
    if (--m.use_remaining == 0 && !crossbow) mob_finish_using(row, m);  // "!useItem.useOnRelease()": completeUsingItem
    return row != kNone;
}

// LivingEntity.completeUsingItem: its time is up. What is eaten or drunk does what it does (Consumable.onConsume), is one fewer,
// and leaves what it leaves in the hand; of anything else nothing comes (Item.finishUsingItem: "return itemStack").
void Game::mob_finish_using(u32& row, ai::Mind& m) {
    const u32 slot = ents_.slot[row], at = slot_of((ents_.living_flags[row] & kOffHand) ? 1 : 0);
    const ItemStack used = equipment(row, at);  // (as it was: what its components say is read of this)
    const item::Edible e = item::edible_of(used);
    if (!e.consumed()) return mob_stop_using(row, m);
    use_sound(row, e, used);
    // "stack.consume(1, user)" - taken here, before what follows, for a draught may be the end of its drinker and what that holds
    // falls then (as a player's: Game::finish_using). UseRemainder.convertIntoRemainder: what is left of the last of it is in the
    // hand; of one that has more the rest is lost (LivingEntity.handleExtraItemsCreatedOnUse: nothing).
    const bool last = used.count() == 1;
    set_mob_item(row, at,
                 !last                               ? used.with_count(used.count() - 1)
                 : e.remainder != item::kNoRemainder ? ItemStack(e.remainder, 1)
                                                     : ItemStack{});
    const auto there = [&] { return (row = ents_.by_slot(slot)) != kNone; };
    if (!there()) return;
    // The listeners (ConsumableListener), then the consumable's own effects.
    if (e.potion) drink_potion(row, used);
    if (!there()) return;
    if (e.stew) {
        std::vector<item::EffectInstance> given;
        item::stew_effects(used, given);
        for (const item::EffectInstance& i : given) add_effect(row, entity::Effect::of(i));
    }
    if (e.ominous)  // "new MobEffectInstance(BAD_OMEN, 120000, value, false, false, true)"
        add_effect(row, {120000, static_cast<u8>(gen::effect::kBadOmen), static_cast<u8>(item::ominous_amplifier(used)),
                         entity::Effect::kShowIcon});
    if (e.food)  // FoodProperties.onConsume: the bite once more; the food and the burp are a player's
        play_sound(e.sound, cb::Sound::kSourceNeutral, ents_.x[row], ents_.y[row], ents_.z[row], 1.0f,
                   1.0f + 0.4f * (random_float() - random_float()));
    if (!e.effects.empty()) consume_effects(row, e.effects);
    if (!there()) return;
    game_event_of(e.drink ? events::kDrink : events::kEat, row);
    if (there()) mob_stop_using(row, m, last);
}

// ---------------------------------------------------------------------------- a crossbow

// CrossbowItem.tryLoadProjectiles, of a mob: its crossbow is loaded with what its other hand - or, of two crossbows, this one -
// holds of what that shoots, an arrow of any kind or a rocket, of which one is taken; and with a plain arrow out of nowhere where
// it holds none (Monster.getProjectile, which no class of one overrides. LivingEntity's own has nothing: what is no Monster loads
// none). False: it is not loaded.
bool Game::mob_load_crossbow(u32 row, u32 hand) {
    const ai::Mind* const m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassMonster)) return false;
    // ProjectileWeaponItem.getHeldProjectile(this, ARROW_OR_FIREWORK): the off hand's, then the main hand's.
    const auto shoots = [](const ItemStack& s) {
        return is(s, item_kind::kArrow) || (!s.empty() && s.item() == gen::item::kFireworkRocket);
    };
    const u32 from = shoots(equipment(row, equip::kOffhand))    ? equip::kOffhand
                     : shoots(equipment(row, equip::kMainhand)) ? equip::kMainhand
                                                                : equip::kCount;
    const ItemStack ammo = from == equip::kCount ? ItemStack(gen::item::kArrow, 1) : equipment(row, from);
    entity::Cold& c = ents_.make_cold(row);
    ItemStack& weapon = c.worn[slot_of(hand)];
    std::vector<ItemStack> drawn;
    const u32 used = draw_ammo(weapon, ammo, false, drawn);
    if (drawn.empty() || !item::load(weapon, drawn)) return false;
    if (used && from != equip::kCount) {
        c.worn[from].shrink(used);
        if (c.worn[from].empty()) c.worn[from] = {};
    }
    // LivingEntity.detectEquipmentUpdates, which is the next thing of its tick: whoever sees it sees it loaded.
    equipment_changed(row, tracker_.shown_equipment(row), c.worn, false);
    tracker_.show_equipment(row, ents_.cold(row)->worn, out_.data());
    return true;
}

// CrossbowAttackMob.performCrossbowAttack(body, crossbowPower): all that the crossbow in its hand is loaded with, at whom it is
// after ("getTarget()", whoever performRangedAttack was given), off by more the easier the game is - and
// onCrossbowAttackPerformed, which is "this.noActionTime = 0" of both classes that have it (Pillager, Piglin). Their
// performRangedAttack is this with 1.6f.
void Game::perform_crossbow_attack(MobTick& t, float power) {
    const u32 hand = is(equipment(t.row, equip::kMainhand), item_kind::kCrossbow) ? 0 : 1;  // ProjectileUtil.getWeaponHoldingHand
    if (is(equipment(t.row, slot_of(hand)), item_kind::kCrossbow)) {
        store_self(t.row, t.self);
        shoot_crossbow(t.row, hand, power, static_cast<float>(14 - static_cast<i32>(difficulty_) * 4),  // rangedAttackUncertainty
                       target_of(t.row, t.mind));
        if (UNLIKELY((t.row = ents_.by_slot(t.slot)) == kNone)) return;
    }
    t.mind.no_action_time = 0;
}

void Game::set_charging_crossbow(u32 row, bool charging) {
    if (const auto fn = hooks_of(ents_.type[row]).charging) fn(*this, row, charging);
}

// CrossbowItem.getChargeDuration(getUseItem(), this): how long the crossbow it draws takes; of one that uses nothing,
// ItemStack.EMPTY's.
i32 Game::crossbow_charge(u32 row, const ai::Mind& m) const {
    if (m.use_item == 0) return item::crossbow_charge_ticks(ItemStack{});
    return item::crossbow_charge_ticks(equipment(row, slot_of((ents_.living_flags[row] & kOffHand) ? 1 : 0)));
}

// Mob.canUseNonMeleeWeapon: "return false". (AbstractSkeleton's says yes of a bow: only a Brain's behaviours ask, and it has
// none.)
bool Game::can_use_non_melee(u32 row, const ItemStack& stack) const {
    const auto fn = hooks_of(ents_.type[row]).non_melee;
    return UNLIKELY(fn != nullptr) && !stack.empty() && fn(*this, row, stack);
}

// BehaviorUtils.isWithinAttackRange(body, target, projectileAttackRangeMargin): of one that shoots with what its main hand holds,
// nearer than that shoots (ProjectileWeaponItem.getDefaultProjectileRange: a bow 15, a crossbow 8) less the margin; else what it
// can hit.
bool Game::within_attack_range(const MobTick& t, u32 target, i32 margin) const {
    const ItemStack& held = equipment(t.row, equip::kMainhand);
    const bool bow = is(held, item_kind::kBow);
    if ((bow || is(held, item_kind::kCrossbow)) && can_use_non_melee(t.row, held)) {
        const double most = static_cast<double>((bow ? 15 : 8) - margin);
        const double dx = ents_.x[target] - t.self.x, dy = ents_.y[target] - t.self.y, dz = ents_.z[target] - t.self.z;
        return dx * dx + dy * dy + dz * dz < most * most;  // Entity.closerThan
    }
    return within_melee_range(t, target);
}

// ---------------------------------------------------------------------------- a spear that is held out

// LivingEntity.wasRecentlyStabbed(target, allowedTime) - and rememberStabbedEntity(target), where it was not. What was so long
// ago that it is not asked for any more gives its place up: a mob has as many as it touched within `within` ticks.
bool Game::recently_stabbed(ai::Mind& m, entity::Handle whom, u64 within) {
    u32 at = ~0u;
    for (u32 i = m.stabbed; i != ~0u; i = stabs_[i].next) {
        const bool recent = time_ - stabs_[i].at < within;
        if (stabs_[i].whom == whom) {
            if (recent) return true;
            at = i;
            break;
        }
        if (!recent) at = i;
    }
    if (at == ~0u) {
        if (free_stab_ != ~0u) {
            at = free_stab_;
            free_stab_ = stabs_[at].next;
        } else {
            at = static_cast<u32>(stabs_.size());
            stabs_.push_back({});
        }
        stabs_[at].next = m.stabbed;
        m.stabbed = at;
    }
    stabs_[at].whom = whom;
    stabs_[at].at = time_;
    return false;
}

// "recentKineticEnemies = null"
void Game::forget_stabbed(ai::Mind& m) {
    while (UNLIKELY(m.stabbed != ~0u)) {
        const u32 at = m.stabbed;
        m.stabbed = stabs_[at].next;
        stabs_[at].next = free_stab_;
        free_stab_ = at;
    }
}

// LivingEntity.stabAttack(weaponSlot, target, baseDamage, dealsDamage, dealsKnockback, dismounts), of what is no player: whom its
// spear touched is hurt by what the spear does (its DAMAGE_TYPE), thrown the way the mob faces - a first time by 0.4 and again by
// its ATTACK_KNOCKBACK -, and thrown off what it sits on. True: something of that was so. (ItemStack.hurtEnemy: nothing, of a
// spear - and it does not wear in a mob's hand, for postHurtEnemy is a player's. LivingEntity.playAttackSound: nothing, of whoever
// holds one.)
bool Game::mob_stab(u32 row, u32 slot, entity::Handle target, float base, bool deals_damage, bool deals_knockback,
                    bool dismounts) {
    const u32 self = ents_.slot[row];
    u32 whom = ents_.resolve(target);
    if (whom == kNone) return false;
    const ItemStack weapon = equipment(row, slot),
                    held = equipment(row, equip::kMainhand);  // (copies: a hit may move what holds them)
    DamageSource source;
    const u32 of_item = item::damage_type_of(weapon);
    source.type = of_item != combat::kNone ? of_item : dmg::kMobAttack;
    source.cause = source.direct = self;
    const item::Hit who{ents_.type[whom], ents_.type[row], ents_.type[row]};
    const float damage = item::enchanted_damage(weapon, who, base);
    const bool dealt = deals_damage && hurt(whom, source, damage);
    if (deals_knockback) {
        // causeExtraKnockback(target, 0.4f, ...), causeExtraKnockback(target, getKnockback(target, source), ...): "if (knockback
        // > 0.0f && target instanceof LivingEntity)" - and the mob is slowed by each.
        const float own =
            item::enchanted_knockback(held, who, static_cast<float>(ents_.attrs.value(self, attr::kAttackKnockback))) / 2.0f;
        bool extra = false;  // comesFromEffect: the second of the two
        for (const float power : {0.4f, own}) {
            whom = ents_.resolve(target), row = ents_.by_slot(self);
            if (!(power > 0.0f) || whom == kNone || row == kNone || !living(whom)) continue;
            const double yaw = static_cast<double>(ents_.yaw[row] * 0.017453292f);
            knockback(whom, static_cast<double>(power), static_cast<double>(phys::mth_sin(yaw)),
                      static_cast<double>(-phys::mth_cos(yaw)), {&source, damage, extra});
            extra = true;
            ents_.vx[row] = ents_.vx[row] * 0.6, ents_.vz[row] = ents_.vz[row] * 0.6;
        }
    }
    bool affected = deals_knockback || dealt;
    whom = ents_.resolve(target);
    if (dismounts && whom != kNone && is_passenger(whom) &&
        !(gen::riding::kRows[ents_.type[whom]].flags & gen::riding::kHeldFast)) {
        affected = true;
        stop_riding(whom);
    }
    if (dealt) post_attack_effects(target, source, &held);  // EnchantmentHelper.doPostAttackEffects
    if (!affected) return false;
    if ((row = ents_.by_slot(self)) != kNone) hurt_somebody(row, ents_.resolve(target));  // "setLastHurtMob(target)"
    return true;
}

}  // namespace server
