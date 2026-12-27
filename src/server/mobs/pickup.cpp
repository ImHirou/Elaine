// SPDX-License-Identifier: GPL-3.0-or-later
// A mob takes up what lies by it (docs/conventions/mob-ai.md) - and is given what a dispenser holds.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Mob (aiStep: its "looting", pickUpItem, equipItemIfPossible, canReplaceCurrentItem, compareArmor, compareWeapons,
//   canReplaceEqualItem, getApproximateAttributeWith, setItemSlotAndDropWhenKilled, canDispenserEquipIntoSlot),
//   LivingEntity (getEquipmentSlotForItem, isEquippableInSlot, canUseSlot, canEquipWithDispenser, setItemSlot,
//   onEquipItem, onItemPickup, take), Zombie, ZombifiedPiglin, AbstractSkeleton and WitherSkeleton (canHoldItem, wantsToPickUp,
//   getPreferredWeaponType), Pig, Strider, AbstractHorse and AbstractNautilus (canUseSlot, canDispenserEquipIntoSlot), Pig,
//   Strider, AbstractNautilus and Camel (getEquipSound, getSaddleSound, isTamed), ArmorStand.canUseSlot,
//   EquipmentDispenseItemBehavior.dispenseEquipment.
// Which mobs may (CanPickUpLoot) is drawn as they are made: Game::finalize_monster (server/mobs/mob_monsters.cpp) and
// Game::egg_on_mob; one that becomes another takes it along (ConversionType: Game::convert_mob). What it leaves of all
// this when it dies is Game::drop_death_loot (server/items/loot.cpp).
//
// What is NOT here:
//   * the dragon of the end, which has no mind: it picks nothing up and a dispenser passes it by, whatever its tag says of
//     CanPickUpLoot.
#include "server/mobs/pickup.hpp"
#include "base/among.hpp"

#include <algorithm>
#include <iterator>

#include "item/codec.hpp"
#include "item/combat.hpp"
#include "item/components.hpp"
#include "item/container.hpp"
#include "item/tool.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace eq = item::equip;
namespace entity_type = proto::gen::entity_type;

namespace pickup {

namespace {

// The value ENCHANTMENTS begins with: how many there are ("getOrDefault(ENCHANTMENTS, EMPTY).entrySet().size()").
u32 enchantment_count(const ItemStack& stack) {
    const item::Patches::Found f = item::effective(stack, item::component::kEnchantments);
    u32 n = 0;
    if (f.state == item::Patches::State::kSet) get_varint_slow(f.value.data(), f.value.data() + f.value.size(), n);
    return n;
}

bool named(const ItemStack& stack) {
    return item::effective(stack, item::component::kCustomName).state == item::Patches::State::kSet;
}

// Mob.canReplaceEqualItem: of two that are worth the same, the one with more enchantments; else the one less worn; else
// the one with a name.
bool can_replace_equal(const ItemStack& found, const ItemStack& current) {
    const u32 enchantments = enchantment_count(found), had = enchantment_count(current);
    if (enchantments != had) return enchantments > had;
    const i32 damage = item::damage_value(found), worn = item::damage_value(current);
    if (damage != worn) return damage < worn;
    return named(found) && !named(current);
}

}  // namespace

bool fits(const ItemStack& stack, u32 type) {
    if (const std::optional<bool> says = item::patched_wearer(stack, type); UNLIKELY(says.has_value())) return *says;
    if (LIKELY(!(stack.info().flags & world::item_flag::kEquipRestricted))) return true;
    const auto* const row = std::lower_bound(std::begin(mobs::kWearers), std::end(mobs::kWearers), stack.item(),
                                             [](const mobs::Wearers& w, u32 item) { return w.item < item; });
    if (row == std::end(mobs::kWearers) || row->item != stack.item()) return false;
    const unsigned short* const first = mobs::kTypes + row->first;
    return std::find(first, first + row->count, static_cast<unsigned short>(type)) != first + row->count;
}

bool can_hold(mobs::ClassMask classes, const ItemStack& stack, bool young_rider) {
    // Zombie.canHoldItem: "itemStack.is(ItemTags.EGGS) && isBaby() && isPassenger() ? false : super.canHoldItem(itemStack)": what
    // the chicken it sits on lays it leaves lying.
    if (UNLIKELY(young_rider) && (classes & mobs::kClassZombie) && base::among(mobs::kEggs, stack.item())) return false;
    // WitherSkeleton.canHoldItem: "!itemStack.is(ItemTags.WITHER_SKELETON_DISLIKED_WEAPONS) && super.canHoldItem(itemStack)"
    return !(classes & mobs::kClassWitherSkeleton) || !base::among(mobs::kWitherSkeletonDislikedWeapons, stack.item());
}

bool wants(mobs::ClassMask classes, const ItemStack& stack, bool young_rider) {
    // Zombie.wantsToPickUp: "itemStack.is(Items.GLOW_INK_SAC) ? false : super.wantsToPickUp(level, itemStack)" - but a
    // zombified piglin's, "return canHoldItem(itemStack)": that one takes a glow ink sac as well.
    if ((classes & mobs::kClassZombie) && !(classes & mobs::kClassZombifiedPiglin) && stack.item() == gen::item::kGlowInkSac)
        return false;
    // AbstractSkeleton.wantsToPickUp: "itemStack.is(ItemTags.SPEARS) ? false : super.wantsToPickUp(level, itemStack)"
    if ((classes & mobs::kClassAbstractSkeleton) && base::among(mobs::kSpears, stack.item())) return false;
    return can_hold(classes, stack, young_rider);
}

std::span<const unsigned short> preferred_weapons(mobs::ClassMask classes) {
    // AbstractSkeleton: "return ItemTags.SKELETON_PREFERRED_WEAPONS"; WitherSkeleton: "return null".
    if (!(classes & mobs::kClassAbstractSkeleton) || (classes & mobs::kClassWitherSkeleton)) return {};
    return mobs::kSkeletonPreferredWeapons;
}

bool can_replace(const ItemStack& found, const ItemStack& current, u32 slot, const Bases& bases,
                 std::span<const unsigned short> preferred) {
    if (current.empty()) return true;
    // getApproximateAttributeWith: what the item's own modifiers make of the mob's base - not its enchantments', and not
    // what the mob has on beside it.
    const auto differs = [&](u32 attribute, double base, bool& better) {
        const double now = item::attribute_with(found, attribute, base, slot);
        const double was = item::attribute_with(current, attribute, base, slot);
        better = now > was;
        return now != was;
    };
    bool better = false;
    if (armor_slot(slot)) {  // compareArmor
        // "EnchantmentHelper.has(currentItemStack, EnchantmentEffectComponents.PREVENT_ARMOR_CHANGE)": the curse of binding
        if (item::enchantments_do(current, gen::combat::kDoesPreventArmorChange)) return false;
        if (differs(gen::attribute::kArmor, bases.armor, better)) return better;
        if (differs(gen::attribute::kArmorToughness, bases.toughness, better)) return better;
        return can_replace_equal(found, current);
    }
    if (slot != eq::kMainhand) return false;
    if (!preferred.empty()) {  // compareWeapons
        const auto of = [&](const ItemStack& s) {
            return std::find(preferred.begin(), preferred.end(), static_cast<unsigned short>(s.item())) != preferred.end();
        };
        const bool had = of(current), has = of(found);
        if (had != has) return has;
    }
    if (differs(gen::attribute::kAttackDamage, bases.attack, better)) return better;
    return can_replace_equal(found, current);
}

void read_inventory(const nbt::Tag& tag, std::span<ItemStack> carried) {
    const nbt::Tag list = tag.get("Inventory");
    if (list.type != nbt::kList) return;
    for (ItemStack& stack : carried) stack = {};
    for (const nbt::Tag e : list.elements())
        if (ItemStack stack; item::stack_from_nbt(e, stack, true) == item::Verdict::kOk) item::add_to(carried, std::move(stack));
}

void write_inventory(std::span<const ItemStack> carried, nbt::Writer& w, bool all) {
    const u32 n = static_cast<u32>(std::ranges::count_if(carried, [](const ItemStack& s) { return !s.empty(); }));
    if (n == 0 && !all) return;
    w.begin_list("Inventory", n ? nbt::kCompound : nbt::kEnd, n);
    for (const ItemStack& stack : carried) {
        if (stack.empty()) continue;
        w.begin_compound();
        item::stack_to_nbt(stack, w);
        w.end_compound();
    }
}

}  // namespace pickup

namespace {

constexpr u32 kNone = entity::kNone;

// Whose classes have a word of their own on a saddle: a pig, a strider and, by AbstractHorse, a camel and a camel husk. Each has
// it on while it lives and is no baby (canUseSlot: Pig's and Strider's "isAlive() && !isBaby()"; AbstractHorse's "&& isTamed()"
// beside that, which a camel always is), and takes it from a dispenser though it picks nothing up (canDispenserEquipIntoSlot:
// Pig's and Strider's "slot == SADDLE || super..."; AbstractHorse's "(slot == BODY || slot == SADDLE) && isTamed() || super..." -
// nothing that is worn on a body is made for a camel).
// (A horse and its kin have theirs by whether they are tame: Game::can_use_slot, Game::dispense_equipment.)
constexpr bool wears_saddle(u32 type) {
    return type == entity_type::kPig || type == entity_type::kStrider || entity::is_camel(type);
}

// LivingEntity.getEquipSound(slot, stack, equippable): "equippable.equipSound()" - but of a saddle Pig's PIG_SADDLE,
// Strider's STRIDER_SADDLE, and Camel's "getSaddleSound()": CAMEL_SADDLE, a camel husk's CAMEL_HUSK_SADDLE. (A nautilus' is
// its hook's.)
item::Sound equip_sound(u32 type, u32 slot, const ItemStack& stack) {
    if (slot == eq::kSaddle) {
        using item::Sound;
        if (type == entity_type::kPig) return Sound::of(gen::sound::kEntityPigSaddle);
        if (type == entity_type::kStrider) return Sound::of(gen::sound::kEntityStriderSaddle);
        if (type == entity_type::kCamel) return Sound::of(gen::sound::kEntityCamelSaddle);
        if (type == entity_type::kCamelHusk) return Sound::of(gen::sound::kEntityCamelHuskSaddle);
        if (entity::is_horse(type)) return Sound::of(gen::sound::kEntityHorseSaddle);  // AbstractHorse's
    }
    return item::equip_sound(stack);
}

}  // namespace

// LivingEntity.canUseSlot: any - but ArmorStand's ("slot != BODY && slot != SADDLE && !isDisabled(slot)": a slot that its
// DisabledSlots shut, a hand while it shows no arms), the saddle of who has a word on it (wears_saddle), what is on the body of
// a happy ghast ("slot != BODY ? super.canUseSlot(slot) : isAlive() && !isBaby()"), and whatever a class of its own says of it
// (a nautilus, a sulfur cube).
bool Game::can_use_slot(u32 row, u32 slot) const {
    const u32 type = ents_.type[row];
    if (const auto fn = hooks_of(type).can_use_slot; UNLIKELY(fn != nullptr))
        if (const Answer says = fn(*this, row, slot); says != Answer::kSuper) return says == Answer::kYes;
    const entity::Cold* c = ents_.cold(row);
    if (slot == eq::kBody && type == entity_type::kHappyGhast) return !dead_or_dying(row) && !(c && is_small(row, *c));
    if (type == entity_type::kArmorStand) {
        // EquipmentSlot.getFilterBit(0): its id - 0 the main hand, 1..4 feet to head, 5 the off hand.
        static constexpr u8 kFilter[eq::kCount] = {0, 5, 1, 2, 3, 4, 6, 7};
        if (slot == eq::kBody || slot == eq::kSaddle) return false;
        if (c && ((c->disabled_slots >> kFilter[slot]) & 1)) return false;
        return slot > eq::kOffhand || (c && (c->bits & entity::cold::kShowArms));
    }
    if (slot == eq::kSaddle && wears_saddle(type)) return !dead_or_dying(row) && !(c && is_small(row, *c));
    // AbstractHorse.canUseSlot, of a donkey and a mule: "slot != SADDLE ? super... : isAlive() && !isBaby() && isTamed()". (Of a
    // horse, the dead ones and a llama "return true".)
    if (slot == eq::kSaddle && UNLIKELY(type == entity_type::kDonkey || type == entity_type::kMule))
        return !dead_or_dying(row) && !(c && is_small(row, *c)) && ents_.horse_flag(row, entity::horse::kTame);
    return true;
}

// LivingEntity.onEquipItem, behind the question whether it is another stack: "if (isSpectator() || ... || firstTick) return; if
// (!isSilent() && equippable != null && slot == equippable.slot()) level().playSeededSound(null, getX(), getY(), getZ(),
// getEquipSound(slot, stack, equippable), getSoundSource(), 1.0f, 1.0f, random.nextLong()); if (doesEmitEquipEvent(slot))
// gameEvent(equippable != null ? EQUIP : UNEQUIP)" - any slot's, but of a player armor's alone.
void Game::equip_heard(u32 row, u32 slot, const ItemStack& stack) {
    const bool player = row < players_.size();
    if (player && players_[row].spectator()) return;
    if (const u32 its = ents_.slot[row];
        !player && its < movers_.size() && movers_[its].kind != gen::physics::kMoverNone && movers_[its].body.first_tick)
        return;
    const entity::Cold* c = ents_.cold(row);
    if (!(c && (c->bits & entity::cold::kSilent)) && stack.equip_slot() == slot) {
        const u32 type = ents_.type[row];
        item::Sound sound = equip_sound(type, slot, stack);
        if (const auto fn = hooks_of(type).equip_sound; UNLIKELY(fn != nullptr)) sound = fn(*this, row, slot, sound);
        play_sound(sound, row, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], 1.0f, 1.0f);
    }
    if (!player || item::humanoid_armor(slot))
        game_event_of(stack.equip_slot() != item::kNoEquipSlot ? events::kEquip : events::kUnequip, row);
}

// LivingEntity.setItemSlot(slot, stack), of whoever is in the world for a tick or more: what is on is heard
// (onEquipItem), a skeleton looks at its goals again, and what it does to the wearer's attributes, and whoever sees it,
// come with the wearer's next tick (detectEquipmentUpdates: a player's own, else Game::show_worn). (What an entity is
// made with is set_mob_item's: its first tick is before it, and onEquipItem says nothing then.)
void Game::equip_in_world(u32 row, u32 slot, ItemStack stack) {
    const bool player = row < players_.size();
    const bool other = !item::same_item_same_components(equipment(row, slot), stack);
    const u32 its = ents_.slot[row];
    if (other) equip_heard(row, slot, stack);
    if (player) {
        Inventory& inv = players_[row].menu.inv;
        static constexpr u8 kSlots[eq::kCount] = {0,           inv::kOffhand, inv::kFeet, inv::kLegs,
                                                  inv::kChest, inv::kHead,    inv::kBody, inv::kSaddle};
        (slot == eq::kMainhand ? inv.selected_item() : inv.items[kSlots[slot]]) = std::move(stack);
        touch_inventory(row);
        return;
    }
    ents_.make_cold(row).worn[slot] = std::move(stack);
    worn_pending_.push_back(ents_.handle(row));
    reassess_weapon(row);  // AbstractSkeleton.onEquipItem
    wake(its);             // (boots of leather stand on powder snow: Body::leather_boots is read by a tick in full)
}

// ---------------------------------------------------------------------------- what lies by a mob

// Mob.aiStep, "looting", of a mob that may (`canPickUpLoot()`: its flag, the caller's to ask, or its class, asked here): every
// item whose box touches its own, grown by a block sideways (getPickupReach: ITEM_PICKUP_REACH, (1, 0, 1), or its class's), that
// may be picked up by now, is one it wants or does not. NoAI does not stop it; without the game rule mob_griefing nobody takes
// anything. True: it took something.
bool Game::pick_up_loot(u32 slot) {
    if (LIKELY(item_slot_.empty()) || !mob_griefing_) return false;
    u32 row = ents_.by_slot(slot);
    const ClassHooks& own_code = hooks_of(ents_.type[row]);
    if (UNLIKELY(own_code.picks_up != nullptr) && !own_code.picks_up(*this, row)) return false;
    const double up = LIKELY(own_code.pickup_reach == nullptr) ? 0.0 : own_code.pickup_reach(*this, row);
    const world::Aabb area = world::inflated(box_of(row), 1.0, up, 1.0);
    // (The cells are by where an item stands; its box reaches half its width further: EntityTypes.ITEM, 0.25.)
    constexpr double kHalf = 0.125;
    item_scratch_.clear();
    item_grid_.for_each(item_cell_of(area.min[0] - kHalf), item_cell_of(area.min[2] - kHalf), item_cell_of(area.max[0] + kHalf),
                        item_cell_of(area.max[2] + kHalf), [&](u32 lies) {
                            if (world::intersects(area, box_of(ents_.by_slot(lies)))) item_scratch_.push_back(lies);
                        });
    if (LIKELY(item_scratch_.empty()) || dead_or_dying(row)) return false;
    // Vanilla hands them out by entity section, and in one as they came into it: the oldest first is that, but for two
    // that lie in two sections.
    std::sort(item_scratch_.begin(), item_scratch_.end(), [&](u32 a, u32 b) { return movers_[a].order < movers_[b].order; });
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[ents_.type[row]]];
    const pickup::Bases bases = pickup_bases(slot);  // (nothing it puts on changes one)
    const bool young_rider = UNLIKELY(is_passenger(row)) && baby_zombie(row);
    bool took = false;
    for (usize i = 0; i < item_scratch_.size(); ++i) {  // by slot: an item that is dropped or gone moves rows
        const u32 lies = item_scratch_[i], k = item_of_slot_[lies];
        if (k == kNone) continue;  // "if (entity.isRemoved() ...": into a stack before it
        // hasPickUpDelay ("pickupDelay > 0": one that a tag set below nought is none), which its own tick counts down: before
        // the mob's in this pass, or after it. (One that came during the pass has had no tick: its delay is all of what it
        // was made with.)
        const u64 ticked = entity_tick_ + (movers_[lies].order < movers_[slot].order ? 1 : 0);
        if (item_pickup_[k] > static_cast<i64>(std::max(item_born_[k], ticked))) continue;
        const ItemStack found = ents_.item[ents_.by_slot(lies)];
        if (found.empty()) continue;
        const Answer says = own_code.wants ? own_code.wants(*this, ents_.by_slot(slot), found) : Answer::kSuper;
        if (says == Answer::kSuper ? !pickup::wants(type.classes, found, young_rider) || !may_hold(ents_.by_slot(slot), found)
                                   : says == Answer::kNo)
            continue;
        if (UNLIKELY(own_code.pick_up != nullptr)) {
            took |= own_code.pick_up(*this, slot, lies);
            if (ents_.by_slot(slot) == kNone) return took;
            continue;
        }
        // pickUpItem: a raider's (server/mobs/raids.cpp), or Mob's.
        if (UNLIKELY(type.classes & mobs::kClassRaider) && raider_takes_banner(slot, lies))
            took = true;
        else
            took |= mob_picks_up(slot, lies, bases);
    }
    return took;
}

// "level.getEntitiesOfClass(ItemEntity.class, area, e -> !e.hasPickUpDelay() && e.isAlive() && ...)", and of what it finds the
// first: of the section that comes first (EntitySectionStorage.forEachAccessibleNonEmptySection: by x from the least up, and in
// one x as the sections' keys sort, z and then y from nought up and those below nought behind) the one that has lain there
// longest. (A goal's of what it goes to: Fox's ALLOWED_ITEMS, Panda.canPickUpAndEat - of which `takes` is what is asked of the
// stack.) Its row; kNone: none is there.
u32 Game::first_item_in(u32 slot, const world::Aabb& area, bool (*takes)(const ItemStack& stack)) const {
    if (LIKELY(item_slot_.empty())) return kNone;
    constexpr double kHalf = 0.125;  // (the cells are by where an item stands: pick_up_loot)
    struct Place {                   // where one is in that order
        i32 x;
        u32 z, y, order;
        auto operator<=>(const Place&) const = default;
    };
    u32 found = kNone;
    Place first{};
    item_grid_.for_each(item_cell_of(area.min[0] - kHalf), item_cell_of(area.min[2] - kHalf), item_cell_of(area.max[0] + kHalf),
                        item_cell_of(area.max[2] + kHalf), [&](u32 lies) {
                            const u32 row = ents_.by_slot(lies), k = item_of_slot_[lies];
                            if (row == kNone || k == kNone) return;
                            const Place at{floor_int(ents_.x[row]) >> 4, static_cast<u32>(floor_int(ents_.z[row]) >> 4),
                                           static_cast<u32>(floor_int(ents_.y[row]) >> 4), movers_[lies].order};
                            if (found != kNone && first < at) return;
                            const u64 ticked = entity_tick_ + (movers_[lies].order < movers_[slot].order ? 1 : 0);
                            if (item_pickup_[k] > static_cast<i64>(std::max(item_born_[k], ticked))) return;
                            if (ents_.item[row].empty() || (takes && !takes(ents_.item[row]))) return;
                            if (world::intersects(area, box_of(row))) found = row, first = at;
                        });
    return found;
}

// Mob.canHoldItem, of a class that says it by a hook.
bool Game::may_hold(u32 row, const ItemStack& stack) const {
    const auto fn = hooks_of(ents_.type[row]).can_hold;
    return LIKELY(fn == nullptr) || fn(*this, row, stack) != Answer::kNo;
}

// What anything a mob finds is weighed over: the bases of its attributes.
pickup::Bases Game::pickup_bases(u32 slot) const {
    const auto base = [&](u32 a) { return ents_.attrs.has(slot, a) ? ents_.attrs.base(slot, a) : 0.0; };
    return {base(gen::attribute::kArmor), base(gen::attribute::kArmorToughness), base(gen::attribute::kAttackDamage)};
}

// Mob.pickUpItem(level, entity): "ItemStack equippedWithStack = equipItemIfPossible(level, itemStack.copy()); if
// (!equippedWithStack.isEmpty())" - what of it is on the mob now is seen to go to it. False: it leaves it lying.
bool Game::mob_picks_up(u32 slot, u32 lies, const pickup::Bases& bases) {
    const ItemStack found = ents_.item[ents_.by_slot(lies)];
    const u32 count = equip_if_possible(slot, found, bases);
    if (count == 0) return false;
    item_picked_up(ents_.by_slot(slot), lies);
    take_item(ents_.by_slot(slot), lies, count);
    return true;
}

// LivingEntity.onItemPickup(entity): "if (entity.getOwner() instanceof ServerPlayer serverPlayer)
// THROWN_ITEM_PICKED_UP_BY_ENTITY.trigger(serverPlayer, entity.getItem(), this)" - its owner is whoever threw it (one who is in
// another dimension by now is nobody here). Each class's pickUpItem says it where vanilla's does; the stack is what lies there at
// that moment, before what is taken of it is.
void Game::item_picked_up(u32 row, u32 lies) {
    const u32 by = item_thrower(lies);
    if (by >= players_.size() || !Criteria::heard(*this, by, trigger::kThrownItemPickedUpByEntity)) return;
    const ItemStack stack = ents_.item[ents_.by_slot(lies)];
    Criteria::thrown_item_picked_up_by_entity(*this, by, stack, row);
}

// LivingEntity.take(entity, count), of so many of what lies there, which are the mob's now: whoever sees the item sees it go to
// it.
void Game::take_item(u32 row, u32 lies, u32 count) {
    const u32 item_row = ents_.by_slot(lies);
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::TakeItemEntity{ents_.net_id(item_row), ents_.net_id(row), count});
    tracker_.broadcast(item_row, {scratch_.data, scratch_.len}, out_.data());
    // "itemStack.shrink(equippedItem.getCount()); if (itemStack.isEmpty()) entity.discard()" (in place: whoever sees
    // it takes that many off it by the packet)
    ents_.item[item_row].shrink(count);
    if (ents_.item[item_row].empty()) remove_item(lies);
}

// Mob.equipItemIfPossible(level, stack): what it wears goes where it is worn, anything else into its main hand - in the
// place of what is there, if it is the better; a piece of armour that is no better than its own into a hand that holds
// nothing. What was there falls by its chance ("Math.max(random.nextFloat() - 0.1f, 0.0f) < dropChance"), or is gone.
// What it takes it leaves whole when it dies (setGuaranteedDrop), and it is a mob that stays (persistenceRequired).
// `bases`: the mob's, of the attributes it compares by. How many of the stack it took; 0: none.
u32 Game::equip_if_possible(u32 slot, const ItemStack& found, const pickup::Bases& bases) {
    u32 row = ents_.by_slot(slot);
    const mobs::ClassMask classes = mobs::kMobs[mobs::kMobOf[ents_.type[row]]].classes;
    // getEquipmentSlotForItem and isEquippableInSlot: a slot of its own that the mob cannot use, or that this is not made
    // for it to wear in, and it is not taken into the hand either ("slot == equippable.slot() && ...").
    u32 where = found.equip_slot();
    if (where == item::kNoEquipSlot)
        where = eq::kMainhand;
    else if (!can_use_slot(row, where) || !pickup::fits(found, ents_.type[row]))
        return 0;
    const auto its_own = hooks_of(ents_.type[row]).preferred_weapon;
    bool replaces = pickup::can_replace(found, equipment(row, where), where, bases,
                                        its_own ? its_own(*this, row) : pickup::preferred_weapons(classes));
    if (const auto fn = hooks_of(ents_.type[row]).replaces; UNLIKELY(fn != nullptr))
        if (const Answer says = fn(*this, row, found, equipment(row, where), where); says != Answer::kSuper)
            replaces = says == Answer::kYes;
    if (pickup::armor_slot(where) && !replaces) {
        where = eq::kMainhand;
        replaces = equipment(row, where).empty();
    }
    if (!replaces || !pickup::can_hold(classes, found, UNLIKELY(is_passenger(row)) && baby_zombie(row)) || !may_hold(row, found))
        return 0;
    if (const ItemStack current = equipment(row, where); !current.empty()) {
        const float chance = ents_.cold(row)->drop_chance[where];
        if (std::max(random_float() - 0.1f, 0.0f) < chance) {
            spawn_item(current, ents_.x[row], ents_.y[row], ents_.z[row], 10);  // spawnAtLocation
            row = ents_.by_slot(slot);
        }
    }
    const u32 count = pickup::taken_of(where, found.count());
    equip_in_world(row, where, found.with_count(count));
    keep_equipped(ents_.by_slot(slot), where);
    return count;
}

// Mob.setGuaranteedDrop(slot) and setPersistenceRequired()
void Game::keep_equipped(u32 row, u32 slot) {
    entity::Cold& c = ents_.make_cold(row);
    c.drop_chance[slot] = pickup::kGuaranteedDrop;
    c.bits |= entity::cold::kPersistent;
}

// ---------------------------------------------------------------------------- what a dispenser puts on

// "level.getEntitiesOfClass(<what lives>.class, new AABB(pos))", for whatever a dispenser does to whoever stands before it: the
// slots of those that live and whose box is in the block `at`, in the order they are looked at. Vanilla's is by section, sixteen
// blocks a side: in one of them the first that came into it - made there, loaded there or walked in - and of two sections the
// one with the lower x, then z. Here it is the one that has been in the world longest (Mover::order: the order they tick in),
// and a player, who comes and goes, is behind them all. So what is still different: one that walked in after a younger one was
// there already, a player who was there first, and two that stand on the two sides of a section's border.
// `led_too`: and of what else a lead may be on, or be held by - a boat, a knot.
void Game::living_in_block(BlockPos at, std::vector<u32>& slots, bool led_too) {
    slots.clear();
    const world::Aabb area{{static_cast<double>(at.x), static_cast<double>(at.y), static_cast<double>(at.z)},
                           {at.x + 1.0, at.y + 1.0, at.z + 1.0}};
    const auto look = [&](u32 slot) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone || !world::intersects(area, box_of(row))) return;
        if (living(row) || (led_too && (entity::is_boat(ents_.type[row]) || ents_.type[row] == entity_type::kLeashKnot)))
            slots.push_back(slot);
    };
    const double reach = static_cast<double>(std::max(push_half_width_, still_half_width_));
    const i32 x0 = push_cell_of(area.min[0] - reach), z0 = push_cell_of(area.min[2] - reach);
    const i32 x1 = push_cell_of(area.max[0] + reach), z1 = push_cell_of(area.max[2] + reach);
    push_grid_.for_each(x0, z0, x1, z1, look);
    still_grid_.for_each(x0, z0, x1, z1, look);
    const auto order = [&](u32 slot) { return slot >= ents_.seats() && slot < movers_.size() ? movers_[slot].order : kNone; };
    std::sort(slots.begin(), slots.end(), [&](u32 a, u32 b) { return order(a) != order(b) ? order(a) < order(b) : a < b; });
}

// EquipmentDispenseItemBehavior.dispenseEquipment(source, dispensed): one of `stack` - which has a slot it is worn in - is
// put on whoever stands in the block `at` with that slot empty, may wear it and lets a dispenser: a player and an
// armour stand do, a mob that may pick things up does, and a pig, a strider and a camel their saddle. False: nobody there.
bool Game::dispense_equipment(BlockPos at, const ItemStack& stack) {
    const u32 where = stack.equip_slot();
    if (!item::dispensable(stack)) return false;
    // LivingEntity.canEquipWithDispenser
    const auto can = [&](u32 row) {
        if (dead_or_dying(row) || (ents_.flags[row] & entity::flag::kGone)) return false;
        const u32 type = ents_.type[row];
        const bool mob = entity_type::kInfo[type].mob;
        if (mob && mobs::kMobOf[type] == mobs::kNoMob) return false;
        if (row < players_.size() && (players_[row].spectator() || players_[row].dead)) return false;
        if (!can_use_slot(row, where) || !pickup::fits(stack, type) || !equipment(row, where).empty()) return false;
        if (!mob || (where == eq::kSaddle && wears_saddle(type))) return true;  // canDispenserEquipIntoSlot
        // AbstractHorse's: "(slot == BODY || slot == SADDLE) && isTamed() || super..."
        if (UNLIKELY(entity::is_horse(type)) && (where == eq::kSaddle || where == eq::kBody) &&
            ents_.horse_flag(row, entity::horse::kTame))
            return true;
        if (const auto fn = hooks_of(type).dispenser_slot; UNLIKELY(fn != nullptr))
            if (const Answer says = fn(*this, row, where); says != Answer::kSuper) return says == Answer::kYes;
        const entity::Cold* c = ents_.cold(row);
        return c && (c->bits & entity::cold::kPickUpLoot);
    };
    u32 found = kNone;  // by its slot: "entities.getFirst()"
    std::vector<u32> there;
    living_in_block(at, there);
    for (const u32 slot : there) {
        if (!can(ents_.by_slot(slot))) continue;
        found = slot;
        break;
    }
    if (found == kNone) return false;
    equip_in_world(ents_.by_slot(found), where, stack.with_count(1));
    if (const u32 row = ents_.by_slot(found); entity_type::kInfo[ents_.type[row]].mob) keep_equipped(row, where);
    return true;
}

}  // namespace server
