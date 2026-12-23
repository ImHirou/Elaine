// SPDX-License-Identifier: GPL-3.0-or-later
// Bundles: what a click with one, or on one, does in any menu; the wheel; and what falls out of one that is shaken.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   BundleItem (overrideStackedOnOther, overrideOtherStackedOnMe, toggleSelectedItem, use, onUseTick, dropContent,
//     onDestroyed), BlockItem.onDestroyed, ItemUtils.onContainerDestroyed
//   AbstractContainerMenu (tryItemClickBehaviourOverride, setSelectedBundleItemIndex, slotsChanged)
//   ServerGamePacketListenerImpl.handleBundleItemSelectedPacket
//
// What a bundle holds, and what goes into it, is item/bundle.hpp's.
//
// A client foresees all of this for itself, a click as what it does over some seconds with the button held down; it is told
// what it foresaw wrongly, as with any click. What is picked by the wheel it says in a packet of its own, and is not told.
//
// What is NOT here: the event DROP_CONTENTS raises for nobody (it has none: a sound).
#include "item/bundle.hpp"

#include "item/codec.hpp"
#include "item/food.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace comp = item::component;

// ---------------------------------------------------------------------------- in a menu

// AbstractContainerMenu.tryItemClickBehaviourOverride: true, and the click is done, where one of the two makes something else
// of it - "carried.overrideStackedOnOther(slot, clickAction, player)" of what is on the cursor, then
// "clicked.overrideOtherStackedOnMe(carried, slot, ...)" of what lies in the slot. (Of all items a bundle alone does.)
bool Menu::bundle_click(i32 slot, bool primary, const Ctx& cx) {
    return (is_bundle(carried) && bundle_onto(slot, primary, cx)) || (is_bundle(at(slot)) && onto_bundle(slot, primary, cx));
}

// BundleItem.overrideStackedOnOther: a bundle on the cursor takes what lies in the slot (the left button), or puts something of
// its own into one that is empty (the right one).
bool Menu::bundle_onto(i32 slot, bool primary, const Ctx& cx) {
    if (primary == at(slot).empty()) return false;
    item::Bundle bundle;
    const u64 before = item::stacks_read;
    if (!bundle.open(carried)) return false;
    works(&carried, 1, kBundleShare), works(&at(slot), 1, kBundleShare);
    if (primary) {
        // Mutable.tryTransfer: "this.tryInsert(slot.safeTake(other.getCount(), maxAmount, player))"
        ItemStack taken;
        if (const u32 room = bundle.room_for(at(slot))) taken = safe_take(slot, at(slot).count(), room, cx);
        cx.fx.push_back(
            Effect::bundle_sound(bundle.insert(taken) > 0 ? gen::sound::kItemBundleInsert : gen::sound::kItemBundleInsertFail));
    } else if (ItemStack one; bundle.take(one)) {
        const u32 all = one.count();
        ItemStack rest = safe_insert(slot, std::move(one), all, cx);
        if (!rest.empty())
            bundle.insert(rest);
        else
            cx.fx.push_back(Effect::bundle_sound(gen::sound::kItemBundleRemoveOne));
    }
    carried = bundle.write(carried);
    read_stacks(before);
    bundle_changed(slot, cx);
    return true;
}

// BundleItem.overrideOtherStackedOnMe: a bundle in a slot takes what is on the cursor (left), or gives something onto one that
// is empty (right). Any other click is as on every stack, and what the wheel had picked is not any more.
bool Menu::onto_bundle(i32 slot, bool primary, const Ctx& cx) {
    if (primary == carried.empty()) {
        at(slot).set_bundle_pick(-1);
        return false;
    }
    item::Bundle bundle;
    const u64 before = item::stacks_read;
    if (!bundle.open(at(slot))) return false;
    works(&carried, 1, kBundleShare), works(&at(slot), 1, kBundleShare);
    // Slot.allowModification: "this.mayPickup(player) && this.mayPlace(this.getItem())"
    const bool allowed = may_pickup(slot, cx) && may_place(slot, at(slot));
    if (primary) {
        const bool in = allowed && bundle.insert(carried) > 0;
        cx.fx.push_back(Effect::bundle_sound(in ? gen::sound::kItemBundleInsert : gen::sound::kItemBundleInsertFail));
    } else if (ItemStack one; allowed && bundle.take(one)) {
        cx.fx.push_back(Effect::bundle_sound(gen::sound::kItemBundleRemoveOne));
        carried = std::move(one);
    }
    at(slot) = bundle.write(at(slot));
    read_stacks(before);
    bundle_changed(slot, cx);
    return true;
}

// What hears of it: BundleItem.broadcastChangesOnContainerMenu - "containerMenu.slotsChanged(player.getInventory())", which of
// the two menus with a crafting grid is slotChangedCraftingGrid, whatever changed, and of the others asks for their own
// container or comes to what is there - and, behind every click on a slot, "slot.setChanged()".
void Menu::bundle_changed(i32 slot, const Ctx& cx) {
    if (kind_ == Kind::kInventory || kind_ == Kind::kCrafting) grid_changed(cx);
    switch (kind_of(slot)) {
        case SlotKind::kCombine: anvil_changed(cx); break;
        case SlotKind::kStationIn: station_changed(cx); break;
        case SlotKind::kEnchantItem:
        case SlotKind::kLapis: enchant_changed(cx); break;
        // (Of a bundle that a component lets a mount wear.)
        case SlotKind::kGear:
            cx.fx.push_back(Effect::mount_gear(slot == 0 ? item::equip::kSaddle : item::equip::kBody, Effect::kGearOther));
            break;
        default: break;
    }
}

void Menu::pick_in_bundle(i32 slot, i32 index, const Containers& c) {
    c_ = c;
    if (slot >= 0 && slot < slot_count()) item::toggle_bundle_pick(at(slot), index);
}

// handleBundleItemSelectedPacket: what the wheel has picked of the bundle in a slot (-1: nothing). Whoever closes a chest says so
// once more behind that, by the number the slot had there: then it is another slot's, as in vanilla.
void Game::on_bundle_item_selected(u32 pi, const sb::BundleItemSelected& b) {
    Player& p = players_[pi];
    if (p.menu.kind() != Menu::Kind::kInventory && !menu_still_valid(pi))
        return;  // (its block may be gone, and its slots with it)
    p.menu.pick_in_bundle(b.slot, b.index, containers(p));
}

// playInsertSound, playRemoveOneSound: "0.8f, 0.8f + random.nextFloat() * 0.4f"; playInsertFailSound: "1.0f, 1.0f". By
// Player.playSound, which its own client plays for itself.
void Game::bundle_sound(u32 pi, u32 sound) {
    const bool fails = sound == gen::sound::kItemBundleInsertFail;
    play_sound(sound, cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], fails ? 1.0f : 0.8f,
               fails ? 1.0f : 0.8f + random_float() * 0.4f, pi);
}

// ---------------------------------------------------------------------------- in a hand

// BundleItem.onUseTick: held up, it is emptied - a stack at once, and after ten ticks one every other tick, for ten seconds
// at the most (getUseDuration).
void Game::bundle_tick(u32 pi, u32 hand, i32 remaining) {
    constexpr i32 kAfterFirst = 10, kBetween = 2;  // TICKS_AFTER_FIRST_THROW, TICKS_BETWEEN_THROWS
    constexpr i32 kAll = static_cast<i32>(kBundleTicks);
    if (remaining != kAll && (remaining >= kAll - kAfterFirst || remaining % kBetween != 0)) return;
    Player& p = players_[pi];
    ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    // dropContent
    if (item::bundle_empty(held) || !may_use(pi, held)) return;
    item::Bundle bundle;
    ItemStack one;
    const u64 before = item::stacks_read;
    const bool falls = bundle.open(held) && bundle.take(one);
    pay_copy(p, (item::stacks_read - before) * item::kStackReadBytes);  // (may_use has asked for its bytes)
    if (!falls) return;
    held = bundle.write(held);
    const u32 item = held.item();
    touch_inventory(pi);
    bundle_sound(pi, gen::sound::kItemBundleRemoveOne);
    drop(pi, std::move(one), true, true);
    // playDropContentsSound: "level.playSound(null, entity.blockPosition(), ..., PLAYERS, 0.8f, 0.8f + random.nextFloat() *
    // 0.4f)"
    play_sound(gen::sound::kItemBundleDropContents, cb::Sound::kSourcePlayers, floor_int(ents_.x[pi]) + 0.5,
               floor_int(ents_.y[pi]) + 0.5, floor_int(ents_.z[pi]) + 0.5, 0.8f, 0.8f + random_float() * 0.4f);
    award_stat(pi, stat::used(item));  // dropContent: a stack at a time
}

// ---------------------------------------------------------------------------- on the ground

// Item.onDestroyed, of an item that was hurt until there was nothing left of it (ItemEntity.hurtServer): what a bundle holds
// (BundleItem), and what a block's item has in it - a shulker box (BlockItem) - lies where it lay.
//
// (A bundle of a creative client's may hold a quarter of a million stacks, each an entity then. One that was filled by hand
// holds ninety-nine at the most.)
void Game::spill_destroyed(const ItemStack& stack, double x, double y, double z) {
    constexpr u32 kMostSpilled = 256;  // (as many as a container's component has slots: ItemContainerContents.MAX_SIZE)
    if (LIKELY(!stack.has_patch())) return;
    const bool block = stack.info().block != gen::kNoBlock;
    if (!block && !is_bundle(stack)) return;
    const u32 type = block ? comp::kContainer : comp::kBundleContents;
    const item::Patches::Found held = item::effective(stack, type);
    if (held.state != item::Patches::State::kSet) return;
    std::vector<item::Contained> all;
    item::contained(type, held.value, all, kMostSpilled);
    for (const item::Contained& c : all)
        if (ItemStack s = item::stack_of(c); !s.empty()) spawn_item(std::move(s), x, y, z, 0);
}

}  // namespace server
