// SPDX-License-Identifier: GPL-3.0-or-later
// Whose slot a number is, what lies in it, and what setting it does (server/items/slots.hpp). From the 26.3 jar:
//   Entity.getSlot of LivingEntity, Player, AbstractHorse, AbstractChestedHorse, AbstractNautilus, Piglin, Pillager,
//   AbstractVillager, ItemEntity, ItemFrame, AbstractArrow (and Arrow.setPickupItemStack), Fireball, ContainerEntity;
//   SlotAccess.forEquipmentSlot; Container.getSlot, and setItem of SimpleContainer, BaseContainerBlockEntity,
//   AbstractFurnaceBlockEntity, HopperBlockEntity, CrafterBlockEntity, ChiseledBookShelfBlockEntity, ShelfBlockEntity,
//   JukeboxBlockEntity, DecoratedPotBlockEntity.
// Not here: Display.ItemDisplay's - there are no displays.
#include "server/items/slots.hpp"

#include "item/food.hpp"
#include "server/mobs/class_hooks.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace block_kind = gen::block_kind;
namespace eq = item::equip;
namespace number = item::slot_number;

namespace {

constexpr u32 kPlayerSlots = 36;  // Inventory.getNonEquipmentItems

// Container.setItem, where it ends: "itemStack.limitSize(getMaxStackSize(itemStack))".
ItemStack limited(ItemStack stack) {
    if (const u32 most = stack.max_stack(); !stack.empty() && stack.count() > most) stack.set_count(most);
    return stack;
}

}  // namespace

bool Game::Slots::pack(const std::vector<ItemStack>& stacks, std::vector<u8>& out, usize most) {
    base::ByteBuf buf;
    out.clear();
    buf.commit(put_varint(buf.reserve(kVarIntMaxBytes), static_cast<u32>(stacks.size())));
    for (const ItemStack& s : stacks) {
        item::write_untrusted(buf, s);
        if (buf.len > most) return false;
    }
    out.assign(buf.data, buf.data + buf.len);
    return true;
}

void Game::Slots::unpack(std::span<const u8> bytes, std::vector<ItemStack>& out) {
    Reader in(bytes);
    for (u32 n = in.varint(); n > 0 && in.ok; --n) {
        ItemStack stack;
        // (What was a stack there is one here; if ever it is not, its place is an empty one.)
        if (item::read_untrusted(in, stack) == item::Verdict::kMalformed) return;
        out.push_back(std::move(stack));
    }
}

// ---------------------------------------------------------------------------- somebody's

Game::Slots::OfEntity::Place Game::Slots::OfEntity::place(u32 row, i32 n) const {
    const u32 type = g.ents_.type[row];
    const auto within = [n](i32 first, u32 count) { return n >= first && n - first < static_cast<i32>(count); };
    const auto at = [n](Of of, i32 first) { return Place{of, static_cast<u32>(n - first)}; };
    if (row < g.players_.size()) {
        if (n == number::kChest) return {kCursor, 0};
        if (within(number::kCrafting, number::kCraftingSlots)) return at(kCraft, number::kCrafting);
        if (within(0, kPlayerSlots)) return at(kInventory, 0);
        if (within(number::kEnderChest, Chest::kSlots)) return at(kEnderChest, number::kEnderChest);
    } else if (g.living(row)) {
        if (n == number::kChest && entity::is_chested_horse(type)) return {kChestOfMount, 0};
        // (Of what lives, a mount alone has a Hold. A camel's inventory and a nautilus' have no places.)
        if (const Hold* const h = g.holds_.find(slot); h && within(number::kMount, h->size)) return at(kHold, number::kMount);
        if (n >= number::kMobInventory && n < number::kChest)
            if (const auto fn = hooks_of(type).slots; fn && within(number::kMobInventory, static_cast<u32>(fn(g, row).size())))
                return at(kCarried, number::kMobInventory);
    } else {
        if (const Hold* const h = g.holds_.find(slot); h && within(0, h->size)) return at(kHold, 0);
        const bool shows = type == entity_type::kItem || entity::is_frame(type) ||
                           (g.is_shot(slot) && (arrow_kind(g.shots_[slot].kind) || g.shots_[slot].kind == kShotSmallFireball ||
                                                g.shots_[slot].kind == kShotLargeFireball));
        if (n == 0 && shows) return {kTheItem, 0};
        return {};
    }
    if (const u32 worn = item::equipment_of_number(n); worn != item::kNoEquipSlot) return {kEquipment, worn};
    return {};
}

ItemStack* Game::Slots::OfEntity::stack_at(u32 row, Place p) {
    switch (p.of) {
        case kCursor: return &g.players_[row].menu.carried;
        case kCraft: return &g.players_[row].menu.craft[p.index];
        case kInventory: return &g.players_[row].menu.inv.items[p.index];
        case kEnderChest: return &g.players_[row].ender[p.index];
        case kHold:
            g.unpack_hold(slot);  // (a boat's, a cart's: getChestVehicleItem)
            return &g.holds_.find(slot)->items[p.index];
        case kCarried: return &hooks_of(g.ents_.type[row]).slots(g, row)[p.index];
        case kTheItem: return &g.ents_.item[row];
        default: return nullptr;
    }
}

bool Game::Slots::OfEntity::has(i32 n) {
    const u32 row = g.ents_.by_slot(slot);
    return row != kNone && place(row, n).of != kNowhere;
}

ItemStack Game::Slots::OfEntity::get(i32 n) {
    const u32 row = g.ents_.by_slot(slot);
    if (row == kNone) return {};
    const Place p = place(row, n);
    if (p.of == kEquipment) return g.equipment(row, p.index);
    if (p.of == kChestOfMount)
        return g.ents_.mount_bit(row, entity::mount::kChest) ? ItemStack(gen::item::kChest, 1) : ItemStack();
    const ItemStack* const lies = stack_at(row, p);
    return lies ? *lies : ItemStack();
}

bool Game::Slots::OfEntity::set(i32 n, ItemStack stack) {
    const u32 row = g.ents_.by_slot(slot);
    if (row == kNone) return false;
    const Place p = place(row, n);
    // (What a client may be made to hold of large stacks is what /give keeps to: Game::may_carry.)
    if (row < g.players_.size() && !may_carry(g.players_[row], stack)) return false;
    switch (p.of) {
        case kNowhere: return false;
        case kCraft: {
            *stack_at(row, p) = std::move(stack);
            // (Its result is told twice: TransientCraftingContainer.setItem says "menu.slotsChanged(this)", and the slot that was
            // set says it again - Player$2.)
            Menu& menu = g.players_[row].menu;
            for (int twice = 0; twice < 2; ++twice) menu.own_grid_changed(g.menu_ctx(row));
            g.apply_effects(row);
            g.touch_inventory(row);
            return true;
        }
        case kCursor:
        case kInventory:
            *stack_at(row, p) = std::move(stack);
            g.touch_inventory(row);
            return true;
        case kEnderChest:
            *stack_at(row, p) = limited(std::move(stack));
            g.touch_inventory(row);
            return true;
        case kEquipment: {
            // createEquipmentSlotAccess: on its head and in its hands anything; else what is made for the slot
            // (getEquipmentSlotForItem: what fits nowhere it may use is a thing for the hand).
            if (p.index != eq::kHead && p.index != eq::kMainhand && p.index != eq::kOffhand && !stack.empty()) {
                const u32 its = stack.equip_slot();
                if (its != p.index || !g.can_use_slot(row, its)) return false;
            }
            g.equip_in_world(row, p.index, std::move(stack));  // setItemSlot
            return true;
        }
        case kChestOfMount: {  // "setChest(...); createInventory()": nobody hears it
            const bool some = !stack.empty();
            if (some && stack.item() != gen::item::kChest) return false;
            if (some == g.ents_.mount_bit(row, entity::mount::kChest)) return true;
            g.ents_.set_mount_bit(row, entity::mount::kChest, some);
            g.renew_hold(slot);
            return true;
        }
        case kHold:
        case kCarried: *stack_at(row, p) = limited(std::move(stack)); return true;
        case kTheItem: break;
    }
    const u32 type = g.ents_.type[row];
    if (entity::is_frame(type)) {
        g.set_framed(row, std::move(stack));
    } else if (type == entity_type::kItem) {
        g.set_lying(slot, std::move(stack));
        g.wake(slot);  // (an empty one is gone with its next tick)
    } else {
        const u8 kind = g.shots_[slot].kind;
        if (stack.empty()) stack = default_shot_item(kind);
        if (!arrow_kind(kind)) {  // Fireball.setItem: "source.copyWithCount(1)"
            g.ents_.set_thrown_item(row, stack.with_count(1));
            g.ents_.shot_flags[row] |= entity::shot::kItemSet;
            return true;
        }
        g.ents_.item[row] = std::move(stack);
        if (type == entity_type::kArrow) g.ents_.set_arrow_color(row, item::potion_color(g.ents_.item[row]));  // updateColor
    }
    return true;
}

bool Game::Slots::OfEntity::changed_within(i32 n, ItemStack stack) {
    const u32 row = g.ents_.by_slot(slot);
    if (row == kNone) return false;
    const bool player = row < g.players_.size();
    if (player && !may_carry(g.players_[row], stack)) return false;
    const Place p = place(row, n);
    if (p.of == kEquipment && !player) {
        // (Nothing is put on: what is there is another than its viewers were told - detectEquipmentUpdates.)
        g.ents_.make_cold(row).worn[p.index] = std::move(stack);
        g.worn_pending_.push_back(g.ents_.handle(row));
        g.wake(slot);
    } else if (p.of == kEquipment) {
        const_cast<ItemStack&>(g.equipment(row, p.index)) = std::move(stack);  // (the player's own, in its inventory)
    } else if (ItemStack* const lies = stack_at(row, p)) {
        // (Of what is an item, shows one or flies as one nobody is told: it is the stack in its SynchedEntityData that is
        // changed, and only `set` marks that as news. Who sees it anew sees it as it is.)
        *lies = std::move(stack);
    }
    if (player) g.touch_inventory(row);
    return true;
}

// ---------------------------------------------------------------------------- a block's

std::span<ItemStack> Game::Slots::OfBlock::stacks(u32& kind, u32& entry) {
    const world::BlockEntityRef* const ref = g.world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return {};
    kind = world::block_info_of(g.world_.block(pos.x, pos.y, pos.z)).kind;
    entry = ref->data;
    if (kind == block_kind::kFurnace) return g.furnaces_[entry].items;
    // (An ender chest's block entity holds nothing, and a campfire's and a lectern's are no Container.)
    if (!chest_kind(kind) || kind == block_kind::kEnderChest || kind == block_kind::kCampfire || kind == block_kind::kLectern)
        return {};
    return {g.chests_[entry].items, container_size(kind)};
}

Game::Slots::OfBlock::Is Game::Slots::OfBlock::look(bool make) {
    u32 kind = 0, entry = 0;
    if (make) g.block_entity_at(pos);
    if (stacks(kind, entry).empty()) return kNone;
    if (kind != block_kind::kFurnace && g.has_loot_table(entry) && !g.unpack_loot(entry)) return kPending;
    return kContainer;
}

bool Game::Slots::OfBlock::has(i32 n) {
    u32 kind = 0, entry = 0;
    return n >= 0 && static_cast<usize>(n) < stacks(kind, entry).size();
}

ItemStack Game::Slots::OfBlock::get(i32 n) {
    u32 kind = 0, entry = 0;
    const std::span<ItemStack> all = stacks(kind, entry);
    return static_cast<usize>(n) < all.size() ? all[static_cast<usize>(n)] : ItemStack();
}

bool Game::Slots::OfBlock::set(i32 n, ItemStack stack) {
    u32 kind = 0, entry = 0;
    const std::span<ItemStack> all = stacks(kind, entry);
    const u32 i = static_cast<u32>(n);
    if (i >= all.size()) return false;
    // (Whatever a block entity holds is on disk with its chunk: marked where vanilla does not say setChanged as well.)
    g.world_.mark_dirty(pos.x, pos.z);
    switch (kind) {
        case block_kind::kFurnace: {
            const bool other = stack.empty() || !item::same_item_same_components(all[i], stack);
            g.furnaces_[entry].set_item(i, limited(std::move(stack)));
            if (i == 0 && other) g.container_changed(pos);
            return true;
        }
        case block_kind::kHopper: all[i] = limited(std::move(stack)); return true;
        case block_kind::kDecoratedPot:
            all[i] = std::move(stack);
            g.show_pot(pos);
            return true;
        case block_kind::kJukebox: g.jukebox_set_item(entry, std::move(stack)); return true;
        case block_kind::kChiseledBookshelf:
            // acceptsItemType: a book goes in; nothing takes out what is there; of anything else nothing comes, and the slot
            // says all the same that it was set.
            if (stack.empty() ? all[i].empty() : !item::is_bookshelf_book(stack.item())) return true;
            all[i] = std::move(stack);
            g.bookshelf_slot_changed(pos, i);
            return true;
        case block_kind::kCrafter: g.chests_[entry].disabled &= static_cast<u16>(~(1u << i)); break;  // setSlotState(slot, true)
        default: break;
    }
    all[i] = limited(std::move(stack));
    g.container_changed(pos);
    if (kind == block_kind::kShelf) g.game_event(gen::game_event::kBlockActivate, pos);  // ShelfBlockEntity.setChanged
    return true;
}

bool Game::Slots::OfBlock::changed_within(i32 n, ItemStack stack) {
    u32 kind = 0, entry = 0;
    const std::span<ItemStack> all = stacks(kind, entry);
    if (static_cast<usize>(n) >= all.size()) return false;
    all[static_cast<usize>(n)] = std::move(stack);
    g.world_.mark_dirty(pos.x, pos.z);
    if (kind == block_kind::kDecoratedPot) g.show_pot(pos);  // (the tag a chunk is sent with)
    if (kind == block_kind::kShelf) g.show_shelf(pos);
    return true;
}

}  // namespace server
