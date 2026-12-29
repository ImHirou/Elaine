// SPDX-License-Identifier: GPL-3.0-or-later
// Eating: an item that is used over time and is gone at the end of it. In 26.x no class but
// the stack's `consumable` component (item/food.hpp), and what its use runs through is
// LivingEntity's "using item" - each function here named after the method it follows:
//
//   Item.use -> Consumable.startConsuming, canConsume, Player.canEat      ->  use_consumable()
//     (of use_item; and of use_item_on, by BlockItem.useOn where no block is placed: Game::on_use_item_on)
//   Consumable.onConsume, FoodProperties.onConsume                         ->  consume_it(), ate_sound()
//   ItemStack.applyAfterUseComponentSideEffects (UseRemainder, UseCooldown) ->  after_use(), of whatever was used
//   LivingEntity.startUsingItem, stopUsingItem, releaseUsingItem           ->  start_using(), stop_using()
//   LivingEntity.updatingUsingItem, updateUsingItem, ItemStack.onUseTick,
//   Consumable.shouldEmitParticlesAndSounds, emitParticlesAndSounds        ->  tick_use()
//   ServerPlayer.completeUsingItem, ItemStack.finishUsingItem              ->  complete_using()
//   ItemCooldowns                                                           ->  on_cooldown(), tick_cooldowns()
//   ItemStack.finishUsingItem, of a mob (a fox)                             ->  mob_consumes()
//
// What a client is told is little: who sees the eater its hand state (LivingEntity's flags:
// using, and which hand) and what it holds once more as it begins; the others the munching,
// every fourth tick once it is under way; at the end the eater entity event 9, and the others
// the last bite and the burp - the eater's own client does all of it by itself. The crumbs are
// the clients' own (Level.addParticle does nothing on a server).
//
// The effects it gives are given when it is eaten (consume_it): what its listeners say - a
// potion's contents, a stew's effects, an ominous bottle's strength, read off the stack - and then
// its own consume effects in their order (server/entities/effects.cpp: consume_effects).
//
// What is NOT here:
//   * vanilla's own sequence of draws: how loud and how high a bite sounds is drawn from the
//     game's source, not from the entity's.
#include <algorithm>
#include <cmath>

#include "item/food.hpp"
#include "item/using.hpp"
#include "server/game.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/records/criteria.hpp"
#include "server/records/tracks.hpp"
#include "world/collide.hpp"
#include "worldgen/mth.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;

namespace {

constexpr u8 kEventUseFinished = 9;  // EntityEvent.USE_ITEM_COMPLETE: Player.handleEntityEvent -> completeUsingItem
using entity::living_flag::kOffHand, entity::living_flag::kUsingItem;

}  // namespace

// ItemCooldowns.isOnCooldown: "getCooldownPercent(item, 0.0f) > 0.0f", of the stack's group.
bool Game::on_cooldown(const Player& p, const ItemStack& stack) const {
    if (LIKELY(p.cooldowns.empty())) return false;
    const item::CooldownGroup g = item::cooldown_group(stack);
    for (const Player::Cooldown& c : p.cooldowns)
        if (c.item == g.item && c.group == g.name) return c.left > 0;
    return false;
}

// ItemCooldowns.addCooldown(stack, ticks) - "cooldowns.put(group, new CooldownInstance(tickCount, tickCount + time))" - and its
// client is told (ServerItemCooldowns.onCooldownStarted).
void Game::add_cooldown(u32 pi, const ItemStack& stack, i32 ticks) {
    Player& p = players_[pi];
    const item::CooldownGroup g = item::cooldown_group(stack);
    std::erase_if(p.cooldowns, [&](const Player::Cooldown& c) { return c.item == g.item && c.group == g.name; });
    if (UNLIKELY(p.cooldowns.size() >= Player::kMostCooldowns))
        end_cooldown(
            pi, static_cast<usize>(std::ranges::min_element(p.cooldowns, {}, &Player::Cooldown::left) - p.cooldowns.begin()));
    // (An end past the last int there is lies behind now, as Java adds: "(float) endTime - ((float) tickCount + a)" is less than
    // nothing, and it is over with the next count.)
    const bool past = java_add(static_cast<i32>(p.ticks), ticks) < 0;
    p.cooldowns.push_back({static_cast<u16>(g.item), past ? 0 : ticks, std::string(g.name)});
    send(pi, cb::Cooldown{g.id(), static_cast<u32>(ticks)});
}

// ServerItemCooldowns.onCooldownEnded: its client is told that this one is over.
void Game::end_cooldown(u32 pi, usize at) {
    Player& p = players_[pi];
    const Player::Cooldown c = std::move(p.cooldowns[at]);
    p.cooldowns.erase(p.cooldowns.begin() + static_cast<std::ptrdiff_t>(at));
    send(pi, cb::Cooldown{c.group.empty() ? world::item_name(c.item) : std::string_view(c.group), 0});
}

// Consumable.startConsuming: who may eat it (Player.canEat: whom nothing hurts, what can always
// be eaten, who is hungry) begins to, and has it at once where it takes no time - CONSUME; else FAIL.
Game::Used Game::use_consumable(u32 pi, const ItemStack& held, u32 hand) {
    Player& p = players_[pi];
    const item::Edible e = item::edible_of(held);
    if (e.food && !((p.abilities().flags & Abilities::kInvulnerable) || e.always || p.food.needs_food())) return Used::kFail;
    if (LIKELY(e.ticks > 0)) {
        start_using(pi, hand, e.ticks);
        return Used::kConsume;
    }
    if (!admit_copy(p, kHadAtOnce * item::patch_bytes(held))) {
        owe_menu(pi);  // (its client has had it, and is shown that it has not)
        return Used::kFail;
    }
    consume_it(pi, e, held, hand);
    return Used::kConsume;
}

// ItemStack.applyAfterUseComponentSideEffects, of a stack that a player used - `before`, as it was then; what became of it is in
// the hand. Where there are fewer of it now, what is left of one (UseRemainder.convertIntoRemainder) is in the hand if that was
// the last, else with the rest of what they carry, or on the ground (ServerPlayer.handleExtraItemsCreatedOnUse) - not for one it
// killed, nor for who has everything. And it is so long before the next (UseCooldown.apply).
void Game::after_use(u32 pi, const ItemStack& before, u32 hand) {
    Player& p = players_[pi];
    Inventory& inv = p.menu.inv;
    ItemStack& now = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    if (now.count() < before.count() && !p.instabuild() && !dead_or_dying(pi)) {
        if (ItemStack left = item::remainder_of(before); !left.empty()) {
            if (UNLIKELY(!may_carry(p, left)))
                drop(pi, std::move(left), false, true);
            else if (now.empty())
                now = std::move(left);
            else if (!inv.add(-1, left, false) || !left.empty())
                drop(pi, std::move(left), false, true);  // Prediction.PREDICTED
            touch_inventory(pi);
        }
    }
    if (const i32 ticks = item::use_cooldown(before); ticks != item::kNoCooldown) add_cooldown(pi, before, ticks);
}

// LivingEntity.startUsingItem.
void Game::start_using(u32 pi, u32 hand, i32 ticks) {
    Player& p = players_[pi];
    if (p.use.remaining > 0) return;  // isUsingItem
    const Inventory& inv = p.menu.inv;
    const ItemStack& stack = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    if (stack.empty()) return;
    p.use = {static_cast<u16>(stack.item()), static_cast<u8>(hand), ticks};
    p.stabbed.clear();  // "if (useItem.has(KINETIC_WEAPON)) recentKineticEnemies = new Object2LongOpenHashMap<>()"
    show_used(pi, hand == 0 ? item::equip::kMainhand : item::equip::kOffhand);
    // (setLivingEntityFlag(1, true), setLivingEntityFlag(2, hand == OFF_HAND): what else there is of them, a spin, stays.)
    ents_.set_living_flags(pi, static_cast<u8>((ents_.living_flags[pi] & ~kOffHand) | kUsingItem | (hand == 0 ? 0 : kOffHand)));
    use_vibration(pi, stack, events::kItemInteractStart);
}

// LivingEntity.startUsingItem's updatePlayersWithNewEquipment: whoever sees it is shown what that hand holds, once more. (That is
// a copy of the whole stack to each of them for every click, and nothing of vanilla's counts those: here there are as many as a
// client's packets may have others told. A heavy one is not copied again - but where it came into the hand in this very tick they
// have not been shown it yet, and a client that is told of the use takes the stack from that hand as it knows it
// (LivingEntity.onSyncedDataUpdated: "useItem = getItemInHand(...)"). Then it goes now, in front of the flag: with its components
// if the purse of whoever uses it and the tick have that much - of thirty kilobytes, before some sixty who look -, else without
// them, which come when their turn does.)
void Game::show_used(u32 row, u32 slot) {
    const u32 viewers = tracker_.viewers(row);
    if (viewers == 0) return;
    const ItemStack& stack = equipment(row, slot);
    const u32 bytes = item::patch_bytes(stack);
    const auto known = [&] {
        const ItemStack* shown = tracker_.shown_equipment(row);
        return shown && item::same_item_same_components(shown[slot], stack);
    };
    const bool heavy = UNLIKELY(bytes > item::kHeavyPatchBytes);
    if (!(heavy ? !known() && may_be_loud() : may_be_loud(1 + bytes / kLoudBytes))) return;
    const bool plain =
        heavy && !tracker_.purses().pay(ents_.slot[row], entity::Purses::framing(bytes) + entity::Purses::copies(bytes, viewers));
    const cb::EquipmentEntry entry{static_cast<u8>(slot), plain ? item::plain_view(stack) : item::view(stack)};
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::SetEquipment{ents_.net_id(row), {&entry, 1}});
    tracker_.broadcast(row, {scratch_.data, scratch_.len}, out_.data());
}

// ItemStack.causeUseVibration: "useEffects != null && useEffects.interactVibrations()" - a spear's is not heard.
void Game::use_vibration(u32 row, const ItemStack& stack, u32 event) {
    if (LIKELY(!listeners_.any()) || !item::use_effects_of(stack).vibrates) return;  // (nor air, which has no components)
    game_event_of(event, row);
}

// LivingEntity.stopUsingItem: the hand it used stays the one its flags name.
void Game::stop_using(u32 pi, bool spent) {
    Player& p = players_[pi];
    // "if (wasUsingItem) useItem.causeUseVibration(this, ITEM_INTERACT_FINISH)" - of the stack as it is by now, wherever that
    // is: the last of it that was eaten, thrown away or taken out of the hand has no components, and is not heard. (Where the
    // hand holds another it is asked of its item: that one was put in its place, whole.)
    if (UNLIKELY(listeners_.any()) && (ents_.living_flags[pi] & kUsingItem) && !spent && p.use.item != 0) {
        const ItemStack& stack = p.use.hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        if (!stack.empty())
            use_vibration(pi, stack.item() == p.use.item ? stack : ItemStack(p.use.item, 1), events::kItemInteractFinish);
    }
    p.use = {};
    players_[pi].stabbed.clear();  // "recentKineticEnemies = null"
    ents_.set_living_flags(pi, static_cast<u8>(ents_.living_flags[pi] & ~kUsingItem));
}

// ...of what it was using in the level it left, where nobody was told that it stopped (take_out): the same ServerPlayer, that
// uses it until ServerPlayer.teleport says otherwise - here.
void Game::stop_used_before(u32 pi, const Player::Use& used) {
    players_[pi].use = used;
    ents_.set_living_flags(pi, static_cast<u8>(ents_.living_flags[pi] | kUsingItem | (used.hand == 0 ? 0 : kOffHand)));
    stop_using(pi);
}

// Entity.playSound, of who uses something: of a player nobody hears it from the server but the others (Player.playSound), of a
// mob whoever is near, unless it is silent. (`sound`: perhaps none.)
void Game::user_sound(u32 row, const item::Sound& sound, float volume, float pitch) {
    const bool player = row < players_.size();
    if (!sound || (!player && silent(row))) return;
    play_sound(sound, row, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], volume, pitch, player ? row : kNone);
}

// Consumable.emitParticlesAndSounds: what is used is heard if it says how. A bite is loud or not and of a pitch about one, a gulp
// half as loud. (LivingEntity.getConsumeSoundOverride: a class of mob with a sound of its own for it - ClassHooks::consumes.)
void Game::use_sound(u32 row, const item::Edible& e, const ItemStack& stack) {
    item::Sound sound = e.sound;
    if (row >= players_.size())
        if (const auto fn = hooks_of(ents_.type[row]).consumes) sound = item::Sound::of(fn(*this, row, stack));
    if (!sound) return;
    if (e.drink)
        return user_sound(row, sound, 0.5f, random_float() * (1.0f - 0.9f) + 0.9f);   // Mth.randomBetween(random, 0.9f, 1.0f)
    const float volume = (random() >> 63) ? 0.5f : 1.0f;                              // "random.nextBoolean() ? 0.5f : 1.0f"
    user_sound(row, sound, volume, 1.0f + 0.2f * (random_float() - random_float()));  // random.triangle(1.0f, 0.2f)
}

// FoodProperties.onConsume, what is heard of it: the bite once more, by the sound the consumable says itself (nobody's own is
// asked for here).
void Game::ate_sound(u32 row, const item::Edible& e) {
    if (e.sound) user_sound(row, e.sound, 1.0f, 1.0f + 0.4f * (random_float() - random_float()));  // random.triangle(1.0f, 0.4f)
}

// A player's own tick, of what it is using (LivingEntity.updatingUsingItem): behind its base tick, before its body travels.
void Game::tick_use(u32 pi) {
    Player& p = players_[pi];
    if (UNLIKELY(p.use.remaining > 0)) {
        const Inventory& inv = p.menu.inv;
        const ItemStack& stack = p.use.hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
        // "ItemStack.isSameItem(getItemInHand(getUsedItemHand()), useItem)": the item, whatever became of the stack.
        // (Of nothing - an eye of ender that was thrown and was the last - nothing is the same item.)
        if (stack.item() != p.use.item) {
            stop_using(pi);
            return;
        }
        // ServerPlayer.updateUsingItem, ahead of LivingEntity's.
        Criteria::using_item(*this, pi, stack);
        const u32 kind = stack.empty() ? u32{gen::item_kind::kEnderEye} : u32{stack.info().kind};
        if (kind == gen::item_kind::kEnderEye) {
            // EnderEyeItem.getUseDuration: "return 0" - "--useItemRemaining == 0" is never so, and the hand stays up until the
            // button is let go of.
            return;
        }
        // LivingEntity.updateUsingItem: ItemStack.onUseTick - and then a tick of it is gone. First what is eaten: "consumeTicks -
        // remaining > (int) (consumeTicks * 0.21875f) && remaining % 4 == 0"
        const item::Edible e = item::edible_of(stack);
        const i32 left = p.use.remaining;
        const u32 hand = p.use.hand;
        if (e.consumed() && left % 4 == 0 && e.ticks - left > static_cast<i32>(static_cast<float>(e.ticks) * 0.21875f))
            use_sound(pi, e, stack);
        if (LIKELY(e.consumed() && !stack.has_patch())) {
            // (nothing else of an item's own that is eaten)
        } else if (item::is_kinetic(stack)) {
            // A weapon that is held out touches what is before it (KineticWeapon.damageEntities) - "return;": its class's own
            // tick of a use is not asked for.
            kinetic_tick(pi, stack, hand, item::use_duration(stack) - left);
        } else if (kind == gen::item_kind::kBrush) {
            brush_tick(pi, hand, left);  // BrushItem.onUseTick: a stroke now and then, until nothing is before it.
        } else if (kind == gen::item_kind::kBundle) {
            bundle_tick(pi, hand, left);  // BundleItem.onUseTick: what is in it falls out
        } else if (kind == gen::item_kind::kCrossbow) {
            // CrossbowItem.onUseTick: heard as it is drawn, and loaded (server/items/ranged_weapons.cpp).
            crossbow_tick(pi, hand, item::kHeldUp - left);
        }
        Player::Use& use = players_[pi].use;
        if (use.remaining <= 0 || --use.remaining != 0) return;
        // "if (... && !useItem.useOnRelease()) completeUsingItem()": a crossbow is not at an end by itself.
        if (kind == gen::item_kind::kCrossbow)
            stop_using(pi);
        else
            complete_using(pi);
    }
}

// ...and of what it may not use yet (ItemCooldowns.tick, at the end of Player.tick: "tickCount++", and whatever has its
// endTime there is over). A cooldown of twenty that a packet began is over in the twentieth tick after it, one of a meal
// that ended in this very tick - behind which this comes - in the nineteenth.
void Game::tick_cooldowns(u32 pi) {
    Player& p = players_[pi];
    for (usize i = 0; i < p.cooldowns.size();) {
        if (p.cooldowns[i].left > 1)
            --p.cooldowns[i++].left;
        else
            end_cooldown(pi, i);
    }
}

// ServerPlayer.completeUsingItem -> ItemStack.finishUsingItem: its time is up, and its client is told. A spyglass is heard, what
// is eaten is eaten (Item.finishUsingItem), and nothing comes of anything else; and then what a use leaves.
void Game::complete_using(u32 pi) {
    Player& p = players_[pi];
    const u32 hand = p.use.hand;
    const ItemStack used = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    const bool spyglass = !used.empty() && used.info().kind == gen::item_kind::kSpyglass;
    const item::Edible e = spyglass ? item::Edible{} : item::edible_of(used);
    // (A heavy one is paid for as in use_consumable. What cannot be is put down: its client takes it for had when it is told so.)
    if (UNLIKELY(e.consumed() && !admit_copy(p, kHadAtOnce * item::patch_bytes(used)))) return stop_using(pi);
    send(pi, cb::EntityEvent{ents_.net_id(pi), kEventUseFinished});
    bool eaten = false;
    if (spyglass) {
        spyglass_sound(pi, gen::sound::kItemSpyglassStopUsing);  // SpyglassItem.finishUsingItem: "stopUsing(entity)"
    } else if (e.consumed()) {
        eaten = true;
        consume_it(pi, e, used, hand);
    }
    after_use(pi, used, hand);
    stop_using(pi, eaten && !p.instabuild() && used.count() == 1);
    if (eaten) touch_inventory(pi);
}

// Consumable.onConsume, of `used` - the stack as it is in the hand, a copy: what its components say is read of this.
void Game::consume_it(u32 pi, const item::Edible& e, const ItemStack& used, u32 hand) {
    Player& p = players_[pi];
    // The last bite as the ones before it, then what hears of it.
    Inventory& inv = p.menu.inv;
    ItemStack& stack = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    use_sound(pi, e, used);
    award_stat(pi, stat::used(used.item()));
    Criteria::consume_item(*this, pi, used);
    // "stack.consume(1, user)" - taken here, before what follows: an effect may be the end of its
    // drinker, and what it carried falls then. (Vanilla takes it after, off the stack that fell:
    // the same is left on the ground, nothing.)
    if (!p.instabuild()) stack.shrink(1);
    // The listeners (ConsumableListener), in the order ItemStack.getAllOfType finds them: what the
    // stack's own patch holds first - its food, a potion's contents, a stew's effects, an ominous bottle's
    // strength - then the item's own (and those three again, where the stack says
    // nothing of them: empty, but for a bottle of no strength).
    namespace component = gen::component;
    const auto listeners = [&](bool of_the_patch) {
        // FoodProperties.onConsume: the bite once more, and the burp
        if (e.food && item::patch_sets(used, component::kFood) == of_the_patch) {
            ate_sound(pi, e);
            if (LIKELY(has_.hunger)) food_add(p.food, e.nutrition, e.saturation);
            user_sound(pi, item::Sound::of(gen::sound::kEntityPlayerBurp), 0.5f, random_float() * (1.0f - 0.9f) + 0.9f);
        }
        if (UNLIKELY(e.potion) && item::patch_sets(used, component::kPotionContents) == of_the_patch) drink_potion(pi, used);
        if (UNLIKELY(e.stew) && item::patch_sets(used, component::kSuspiciousStewEffects) == of_the_patch) {
            std::vector<item::EffectInstance> given;
            item::stew_effects(used, given);
            for (const item::EffectInstance& i : given)
                add_effect(pi, entity::Effect::of(i));  // "new MobEffectInstance(effect, duration)"
        }
        if (UNLIKELY(e.ominous) && item::patch_sets(used, component::kOminousBottleAmplifier) == of_the_patch)
            // "new MobEffectInstance(BAD_OMEN, 120000, value, false, false, true)"
            add_effect(pi, {120000, static_cast<u8>(gen::effect::kBadOmen), static_cast<u8>(item::ominous_amplifier(used)),
                            entity::Effect::kShowIcon});
    };
    if (UNLIKELY(used.has_patch())) listeners(true);
    listeners(false);
    // ...then the consumable's own effects, in their order.
    if (!e.effects.empty()) consume_effects(pi, e.effects);
    game_event_of(e.drink ? events::kDrink : events::kEat, pi);
    touch_inventory(pi);
}

// TeleportRandomlyConsumeEffect.apply, of a player: sixteen tries at a place within `diameter` of
// where it stands, each LivingEntity.randomTeleport (lands_at).
void Game::teleport_randomly(u32 pi, float diameter, bool trail) {
    constexpr u8 kEventTeleport = 46;          // EntityEvent.TELEPORT: the particles along its way
    constexpr u32 kLevelEventTeleport = 2017;  // LevelEvent.PARTICLES_TELEPORT_TRAIL: from the block it left, by where it went
    float height = pose_size(ents_.pose[pi]).height;
    double x0 = ents_.x[pi], y0 = ents_.y[pi], z0 = ents_.z[pi];
    for (u32 attempt = 0; attempt < 16; ++attempt) {
        double xx = x0 + (random_double() - 0.5) * static_cast<double>(diameter);
        const double drawn = y0 + (random_double() - 0.5) * static_cast<double>(diameter);
        // "Math.clamp(..., level.getMinY(), level.getMinY() + level.getLogicalHeight() - 1)": not over the nether's roof
        const i32 top = world_.min_y() + dim_type_.logical_height - 1;
        double y = worldgen::clamp(drawn, static_cast<double>(world_.min_y()), static_cast<double>(top));
        double zz = z0 + (random_double() - 0.5) * static_cast<double>(diameter);
        if (UNLIKELY(is_passenger(pi))) {  // "if (user.isPassenger()) user.stopRiding()", whatever comes of the try
            stop_riding(pi);
            x0 = ents_.x[pi], y0 = ents_.y[pi], z0 = ents_.z[pi];
            height = pose_size(ents_.pose[pi]).height;
        }
        if (!lands_at(xx, y, zz, 0.6f, height)) continue;
        // ServerPlayer.teleportTo(x, y, z): there, turned as it is and moving as it does. It does not reset where the connection
        // has it (resetPosition), as a command's does: this tick of its ends where it began (Game::go_back).
        const std::array<double, 3> began = players_[pi].first_good;
        constexpr u32 kDelta = kRelDeltaX | kRelDeltaY | kRelDeltaZ | kRelRotateDelta;  // Relative.DELTA
        if (!teleport(pi, xx, y, zz, kDelta | kRelYRot | kRelXRot, ents_.yaw[pi], ents_.pitch[pi], false)) continue;
        players_[pi].first_good = began;
        game_event(events::kTeleport, x0, y0, z0, pi);
        entity_event(pi, kEventTeleport);
        play_sound(gen::sound::kItemChorusFruitTeleport, cb::Sound::kSourcePlayers, xx, y, zz, 1.0f, 1.0f);
        if (trail)  // directionalParticles
            teleport_trail(kLevelEventTeleport, {floor_int(x0), floor_int(y0), floor_int(z0)},
                           {floor_int(xx), floor_int(y), floor_int(zz)});
        Tracks::reset_fall_distance(*this, pi);
        reset_impulse(pi);  // resetCurrentImpulseContext
        return;
    }
}

// ItemStack.finishUsingItem(level, this) -> Consumable.onConsume, of what a mob has in a slot - a fox, what is in its mouth:
// heard as a player's bite is, and what it gives given; one of it is gone. Where that was the last, what is left of it
// (UseRemainder: a bowl) is put in its place, as its class does ("if (!remainingFood.isEmpty()) setItemSlot(slot,
// remainingFood)") - of more than one nothing comes of that (LivingEntity.handleExtraItemsCreatedOnUse is a player's). A stack
// that is not consumed stays as it is.
void Game::mob_consumes(u32 slot, u32 equip_slot) {
    u32 row = ents_.by_slot(slot);
    if (row == kNone) return;
    const ItemStack used = equipment(row, equip_slot);  // (the stack as it was: what its components say is read of this)
    const item::Edible e = item::edible_of(used);
    if (!e.consumed()) return;
    use_sound(row, e, used);  // emitParticlesAndSounds
    // "stack.consume(1, user)": taken here, before what follows, as a player's is (consume_it).
    ents_.make_cold(row).worn[equip_slot].shrink(1);
    worn_pending_.push_back(ents_.handle(row));
    mob_consumed(slot, used);
    if (used.count() != 1) return;
    if (ItemStack left = item::remainder_of(used); !left.empty() && (row = ents_.by_slot(slot)) != kNone)
        equip_in_world(row, equip_slot, std::move(left));
}

// Consumable.onConsume, of a mob that ate or drank `used` - which is one fewer already: the listeners (ConsumableListener) in the
// order of its components, then the consumable's own effects, and what tells of it. The mob may be gone behind it.
void Game::mob_consumed(u32 slot, const ItemStack& used) {
    u32 row = ents_.by_slot(slot);
    if (row == kNone) return;
    const item::Edible e = item::edible_of(used);
    namespace component = gen::component;
    const auto listeners = [&](bool of_the_patch) {
        if (e.food && item::patch_sets(used, component::kFood) == of_the_patch) ate_sound(row, e);  // the bite once more
        if (UNLIKELY(e.potion) && item::patch_sets(used, component::kPotionContents) == of_the_patch) drink_potion(row, used);
        if (UNLIKELY(e.potion) && (row = ents_.by_slot(slot)) == kNone) return;  // (which may have been its end)
        if (UNLIKELY(e.stew) && item::patch_sets(used, component::kSuspiciousStewEffects) == of_the_patch) {
            std::vector<item::EffectInstance> given;
            item::stew_effects(used, given);
            for (const item::EffectInstance& i : given) add_effect(row, entity::Effect::of(i));
        }
        if (UNLIKELY(e.ominous) && item::patch_sets(used, component::kOminousBottleAmplifier) == of_the_patch)
            add_effect(row, {120000, static_cast<u8>(gen::effect::kBadOmen), static_cast<u8>(item::ominous_amplifier(used)),
                             entity::Effect::kShowIcon});
        row = ents_.by_slot(slot);
    };
    listeners(true);
    if (row != kNone) listeners(false);
    if (row != kNone && !e.effects.empty()) consume_effects(row, e.effects);
    if ((row = ents_.by_slot(slot)) == kNone) return;
    game_event_of(e.drink ? events::kDrink : events::kEat, row);
}

// TeleportRandomlyConsumeEffect.apply, of a mob: as teleport_randomly's of a player, by how large it is - it is simply there
// (LivingEntity.randomTeleport: "teleportTo(xx, y, zz)", and its navigation stops).
bool Game::mob_teleports_randomly(u32 slot, float diameter, bool trail) {
    constexpr u8 kEventTeleport = 46;
    constexpr u32 kLevelEventTeleport = 2017;
    for (u32 attempt = 0; attempt < 16; ++attempt) {
        u32 row = ents_.by_slot(slot);
        double xx = ents_.x[row] + (random_double() - 0.5) * static_cast<double>(diameter);
        const double drawn = ents_.y[row] + (random_double() - 0.5) * static_cast<double>(diameter);
        const i32 top = world_.min_y() + dim_type_.logical_height - 1;
        double y = worldgen::clamp(drawn, static_cast<double>(world_.min_y()), static_cast<double>(top));
        double zz = ents_.z[row] + (random_double() - 0.5) * static_cast<double>(diameter);
        if (UNLIKELY(is_passenger(row))) {  // "if (user.isPassenger()) user.stopRiding()", whatever comes of the try
            stop_riding(row);
            if ((row = ents_.by_slot(slot)) == kNone) return false;
        }
        const double x0 = ents_.x[row], y0 = ents_.y[row], z0 = ents_.z[row];
        const PoseSize size = size_of(row);
        if (!lands_at(xx, y, zz, size.width, size.height)) continue;
        snap_mob(row, xx, y, zz);
        position_passengers(row);
        entity_event(row, kEventTeleport);
        if (ai::Mind* m = mind_of(slot)) ai::nav_stop(m->nav, path_pool_);
        game_event(events::kTeleport, x0, y0, z0, row);
        // "if (user instanceof Fox) { FOX_TELEPORT, NEUTRAL } else { CHORUS_FRUIT_TELEPORT, PLAYERS }"
        const bool fox = ents_.type[row] == gen::entity_type::kFox;
        if (!silent(row))
            play_sound(fox ? gen::sound::kEntityFoxTeleport : gen::sound::kItemChorusFruitTeleport,
                       fox ? cb::Sound::kSourceNeutral : cb::Sound::kSourcePlayers, xx, y, zz, 1.0f, 1.0f);
        if (trail)
            teleport_trail(kLevelEventTeleport, {floor_int(x0), floor_int(y0), floor_int(z0)},
                           {floor_int(xx), floor_int(y), floor_int(zz)});
        movers_[slot].body.fall_distance = 0;  // resetFallDistance (resetCurrentImpulseContext: a player's)
        return true;
    }
    return false;
}

// LivingEntity.randomTeleport(x, y, z, .., #consumable_does_not_teleport_to - a tag that the jar has nothing in): down from there
// to the first block that can be stood on (#entities_can_teleport_to), and there if a body so large fits in and is in no liquid,
// nor in or on what is in that tag. `y`: where that is; and it is held within the world border ("worldBorder.clampVec3ToBound(xx,
// y, zz)"), which moves `x` and `z`. (Where no chunk is there is air all the way down.)
bool Game::lands_at(double& x, double& y, double& z, float width, float height) {
    x = world_.border().clamp_x(x), z = world_.border().clamp_z(z);
    const i32 bx = floor_int(x), bz = floor_int(z);
    for (i32 by = floor_int(y); by > world_.min_y(); y = y - 1.0) {
        --by;
        const u32 onto = world::block_of(world_.block(bx, by, bz));
        if (!item::teleports_onto(onto)) continue;
        // checkPositionAndTeleport: this one, or none of this try.
        if (UNLIKELY(item::keeps_consumers_off(onto))) return false;
        const world::Aabb box = world::entity_box(x, y, z, width, height);
        if (!no_collision(box) || world::border_meets(world_.border(), x, z, box))
            return false;                                                        // "level.noCollision(x, z, aabb)"
        for (i32 cy = floor_int(box.min[1]); cy <= floor_int(box.max[1]); ++cy)  // containsAnyLiquid
            for (i32 cz = floor_int(box.min[2]); cz <= floor_int(box.max[2]); ++cz)
                for (i32 cx = floor_int(box.min[0]); cx <= floor_int(box.max[0]); ++cx)
                    if (const world::BlockState in = world_.block(cx, cy, cz);
                        world::fluid_of(in) != 0 || UNLIKELY(item::keeps_consumers_off(world::block_of(in))))
                        return false;
        return true;
    }
    return false;
}

// "level.levelEvent(type, origin, BlockUtil.clampedPackDifferenceInPosition(origin, target, 127, 127, 127))"
void Game::teleport_trail(u32 type, BlockPos origin, BlockPos target) {
    const auto packed = [](i32 from, i32 to) { return (std::clamp(to - from, -127, 127) + 127) & 255; };
    level_event(type, origin, packed(origin.x, target.x) << 16 | packed(origin.y, target.y) << 8 | packed(origin.z, target.z));
}

}  // namespace server
