// SPDX-License-Identifier: GPL-3.0-or-later
// What a player puts on somebody else, and takes off it again: a saddle, a harness, the armor of a nautilus by a click with it,
// all of those and a carpet, a horse's and a wolf's armor by a click with shears (docs/conventions/riding.md, "What it wears").
// One way for every mob: whose hand it is asks nothing of what the mob is but whether it may wear the thing (Game::can_use_slot).
//
// The rules are vanilla's, read from the 26.3 jar:
//   ItemStack.interactLivingEntity, its first half; Equippable.equipOnTarget; Mob.setGuaranteedDrop
//   Entity.interact, the shears of it; Mob.canShearEquipment, attemptToShearEquipment, shearItem
// Which items (Equippable.equipOnInteract, canBeSheared, shearingSound) is gen::combat's (kPutOnOthers, kShornOff).
//
// What is NOT here:
//   * the leashes that shears cut (Entity.shearOffAllLeashConnections), which goes first: server/entities/leashes.cpp;
//   * what a Shearable leaves (a sheep, a mooshroom, a snow golem, a bogged): its class's (Game::mob_interact).
#include "entity/riding.hpp"
#include "entity/variants.hpp"
#include "item/combat.hpp"
#include "item/equippable.hpp"
#include "phys/riding.hpp"
#include "server/mobs/behaviors.hpp"
#include "server/mobs/goals.hpp"
#include "server/mobs/pickup.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_RIDING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace eq = item::equip;

namespace {

constexpr u32 kNone = entity::kNone;

const ItemStack& in_hand(const Inventory& inv, u32 hand) {
    return hand == cb::SwingAnimation::kMainHand ? inv.selected_item() : inv.items[inv::kOffhand];
}

}  // namespace

// ItemStack.interactLivingEntity: "if (equippable != null && equippable.equipOnInteract())" what Equippable.equipOnTarget makes
// of it - one of the stack on whom it is made for, if that lives and has nothing there: "target.setItemSlot(slot,
// itemStack.split(1)); if (target instanceof Mob mob) mob.setGuaranteedDrop(slot)". (No more than that: unlike one that picks
// something up, or is dressed by a dispenser, it is no mob that stays for it.) kPass: the item's own say is asked.
Game::Used Game::equip_on_target(u32 pi, u32 row, u32 hand) {
    const ItemStack& held = in_hand(players_[pi].menu.inv, hand);
    if (LIKELY(!item::put_on_others(held))) return Used::kPass;
    const u32 where = held.equip_slot();
    // isEquippableInSlot, hasItemInSlot, isAlive
    if (!can_use_slot(row, where) || !item::fits(held, ents_.type[row]) || !equipment(row, where).empty() || dead_or_dying(row))
        return Used::kPass;
    const u32 slot = ents_.slot[row];
    equip_in_world(row, where, held.with_count(1));
    consume(pi, hand);  // (Player.interactOn gives a creative player its count back)
    if ((row = ents_.by_slot(slot)) != kNone && entity_type::kInfo[ents_.type[row]].mob)
        ents_.make_cold(row).drop_chance[where] = pickup::kGuaranteedDrop;
    return Used::kSuccess;
}

// Entity.interact of a Mob: "if (heldItem.is(Items.SHEARS) && target.canShearEquipment(player) &&
// !player.isSecondaryUseActive() && target.attemptToShearEquipment(player, hand, heldItem)) return SUCCESS". Of all it has on
// where that is worn ("equippable.slot() != slot": what it holds in a hand stays there), in the order of the slots, the first
// that shears take off, unless it is cursed to stay (PREVENT_ARMOR_CHANGE: the curse of binding) and the player no creative one;
// one a click.
Game::Used Game::shear_equipment(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    if (LIKELY(in_hand(p.menu.inv, hand).item() != gen::item::kShears) || in_hand(p.menu.inv, hand).empty()) return Used::kPass;
    const u32 type = ents_.type[row];
    // Mob.canShearEquipment: "!isVehicle()"; Wolf's: "isOwnedBy(player)"; AbstractVillager's: "false"
    if (p.shift || type == entity_type::kVillager || type == entity_type::kWanderingTrader ||
        (type == entity_type::kWolf ? !owned_by(row, pi) : is_vehicle(row)))
        return Used::kPass;
    u32 where = 0;
    for (; where < eq::kCount; ++where) {
        const ItemStack& worn = equipment(row, where);
        if (!item::shorn_off(worn) || worn.equip_slot() != where) continue;
        if (!item::enchantments_do(worn, gen::combat::kDoesPreventArmorChange) || p.instabuild()) break;
    }
    if (where == eq::kCount) return Used::kPass;

    // Mob.shearItem: the shears wear; it is off, "gameEvent(GameEvent.SHEAR, player)", and lies where who rides the mob would
    // sit, as it is not turned with it ("getAttachments().getAverage(PASSENGER)", "spawnAtLocation(level, itemStackToShear,
    // offset)"); "PLAYER_SHEARED_EQUIPMENT.trigger(player, itemStackToShear, this)"; and it is heard last.
    const ItemStack taken = equipment(row, where);
    const item::Sound sound = item::shearing_sound(taken);
    const u32 slot = ents_.slot[row];
    hurt_and_break(pi, hand, 1);
    double at[3];
    if (entity::is_camel(type)) {
        // (Its points are the default ones of its pose's size: one, on top of it.)
        at[0] = 0.0, at[1] = static_cast<double>(camel_size(row).height), at[2] = 0.0;
    } else {
        const gen::riding::Row& seats = gen::riding::kRows[type];
        phys::mean_point(Behaviors::is_baby(*this, row) ? seats.young : seats.grown, at);
    }
    equip_in_world(row, where, ItemStack());
    game_event_of(events::kShear, row, pi);
    // ("if (spawnAtLocation(..) != null)": of what is as worn as it can be nothing is left, and no advancement hears of it.)
    if (!item::broken(taken)) {
        spawn_item(taken, ents_.x[row] + at[0], ents_.y[row] + at[1], ents_.z[row] + at[2], 10);
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kSuccess;
        Criteria::player_sheared_equipment(*this, pi, taken, row);
    }
    if (sound && !silent(row))  // "equippable.shearingSound().ifPresent(this::playSound)"
        play_sound(sound, row, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], 1.0f, 1.0f);
    return Used::kSuccess;
}

}  // namespace server
