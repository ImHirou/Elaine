// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/items/inventory.hpp"

#include <bit>

#include "item/codec.hpp"
#include "item/food.hpp"
#include "item/recipe_tables.hpp"
#include "item/recipes.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "server/blocks/enchanting.hpp"
#include "server/mobs/pickup.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace equip = item::equip;
using item::matches;
using item::same_item;
using item::same_item_same_components;

namespace {

constexpr u32 kNoLimit = 0x7FFFFFFF;  // Integer.MAX_VALUE where vanilla passes "as many as there are"
constexpr u32 kContainerLimit = 99;   // Container.getMaxStackSize()

constexpr i32 kInventorySlots = 36;  // addStandardInventorySlots: 27 + 9, the tail of every menu

// Menu::Ctx::recipes; of one that says nothing of them this thread's, which nobody keeps.
std::shared_ptr<const item::Recipes> listed_by(const Menu::Ctx& cx) {
    return LIKELY(cx.recipes) ? *cx.recipes : std::shared_ptr<const item::Recipes>(std::shared_ptr<void>(), &item::recipes());
}

// HorseInventoryMenu: slot 0 is its saddle's, slot 1 its armour's.
u32 gear_slot(i32 slot) { return slot == 0 ? equip::kSaddle : equip::kBody; }

// InventoryMenu.SLOT_IDS: slots 5..8 are head, chest, legs, feet.
u32 armor_slot(i32 slot) { return equip::kHead - static_cast<u32>(slot - menu_slot::kArmorFirst); }

// The Inventory.getMaxStackSize(stack) of Container: what one slot takes of it.
u32 container_max(const ItemStack& s) { return std::min(kContainerLimit, s.max_stack()); }

}  // namespace

// ---------------------------------------------------------------------------- Inventory

i32 Inventory::free_slot() const {
    for (u32 i = 0; i < inv::kItems; ++i)
        if (items[i].empty()) return static_cast<i32>(i);
    return -1;
}

i32 Inventory::slot_with_remaining_space(const ItemStack& s) const {
    // hasRemainingSpaceForItem: the same thing, stackable, and not full.
    const auto room = [&](const ItemStack& in) {
        return !in.empty() && same_item_same_components(in, s) && in.stackable() && in.count() < container_max(in);
    };
    if (room(items[selected])) return selected;
    if (room(items[inv::kOffhand])) return inv::kOffhand;
    for (u32 i = 0; i < inv::kItems; ++i)
        if (room(items[i])) return static_cast<i32>(i);
    return -1;
}

i32 Inventory::find_matching(const ItemStack& s) const {
    for (u32 i = 0; i < inv::kItems; ++i)
        if (!items[i].empty() && same_item_same_components(s, items[i])) return static_cast<i32>(i);
    return -1;
}

i32 Inventory::suitable_hotbar_slot() const {
    for (u32 i = 0; i < inv::kHotbarSize; ++i) {
        const u32 slot = (selected + i) % inv::kHotbarSize;
        if (items[slot].empty()) return static_cast<i32>(slot);
    }
    for (u32 i = 0; i < inv::kHotbarSize; ++i) {
        const u32 slot = (selected + i) % inv::kHotbarSize;
        if (!items[slot].enchanted()) return static_cast<i32>(slot);
    }
    return selected;
}

bool Inventory::add(i32 slot, ItemStack& stack, bool infinite) {
    if (stack.empty()) return false;
    if (stack.damaged()) {  // a damaged item never joins another: it takes a slot of its own
        if (slot == -1) slot = free_slot();
        if (slot >= 0) {
            items[slot] = stack.take();
            return true;
        }
        if (infinite) {
            stack.set_count(0);
            return true;
        }
        return false;
    }
    // addResource, until nothing more goes in.
    u32 before;
    do {
        before = stack.count();
        i32 to = slot;
        if (to == -1) {
            to = slot_with_remaining_space(stack);
            if (to == -1) to = free_slot();
        }
        if (to == -1) break;
        ItemStack& in = items[to];
        const u32 cap = container_max(in.empty() ? stack : in);
        const u32 moved = std::min(stack.count(), cap - std::min(in.count(), cap));
        if (moved == 0) break;
        if (in.empty())
            in = stack.with_count(moved);
        else
            in.grow(moved);
        stack.shrink(moved);
    } while (!stack.empty() && stack.count() < before);
    // Vanilla compares with the count before the *last* round: a stack that went in partly and
    // then stuck reports failure, and in creative its rest is destroyed.
    if (stack.empty()) return true;
    if (infinite) {
        stack.set_count(0);
        return true;
    }
    return false;
}

void Inventory::place_back(ItemStack stack, bool infinite, Effects& fx) { put_back(stack, infinite, fx, true); }

void Inventory::put_back(ItemStack& stack, bool infinite, Effects& fx, bool tell) {
    while (!stack.empty()) {
        i32 slot = slot_with_remaining_space(stack);
        if (slot == -1) slot = free_slot();
        if (slot == -1) {  // no room: it falls to the ground (Prediction.SERVER_ONLY: the client is told to swing)
            fx.push_back(Effect::drop(stack, false, false));
            return;
        }
        const u32 room = stack.max_stack() - std::min(items[slot].count(), stack.max_stack());
        if (room == 0) return;  // cannot be: the slot was chosen for having room
        ItemStack part = stack.split(room);
        if (add(slot, part, infinite) && tell) fx.push_back(Effect::inventory_slot(static_cast<u32>(slot), items[slot]));
    }
}

void Inventory::pick_slot(i32 slot) {
    selected = static_cast<u8>(suitable_hotbar_slot());
    std::swap(items[selected], items[slot]);
}

void Inventory::add_and_pick(ItemStack s) {
    selected = static_cast<u8>(suitable_hotbar_slot());
    if (!items[selected].empty()) {
        if (const i32 free = free_slot(); free != -1) items[free] = std::move(items[selected]);
    }
    items[selected] = std::move(s);
}

// ---------------------------------------------------------------------------- slots

i32 Menu::inventory_base() const {
    switch (kind_) {
        case Kind::kInventory: return menu_slot::kInvFirst;
        case Kind::kChest: return static_cast<i32>(slots_);
        case Kind::kFurnace: return static_cast<i32>(Furnace::kSlots);
        case Kind::kAnvil: return 3;  // ItemCombinerMenu.getInventorySlotStart: behind the result slot
        case Kind::kStonecutter: return 2;
        case Kind::kMerchant:  // MerchantMenu.INV_SLOT_START
        case Kind::kGrindstone:
        case Kind::kCartography: return 3;
        case Kind::kLoom:
        case Kind::kSmithing: return 4;
        case Kind::kBrewing: return 5;      // BrewingStandMenu.INV_SLOT_START
        case Kind::kLectern: return 1;      // (LecternMenu has no inventory slots: slot_count)
        case Kind::kBeacon: return 1;       // BeaconMenu.INV_SLOT_START
        case Kind::kEnchantment: return 2;  // (EnchantmentMenu: its two, then the inventory's)
        case Kind::kMount:
            return 2 + 3 * static_cast<i32>(rows_);  // AbstractMountInventoryMenu: SLOT_INVENTORY_START, INVENTORY_ROWS
        default: return 10;                          // CraftingMenu.INV_SLOT_START
    }
}

i32 Menu::slot_count() const {
    if (kind_ == Kind::kLectern) return 1;
    return kind_ == Kind::kInventory ? menu_slot::kCount : inventory_base() + kInventorySlots + (crafter() ? 1 : 0);
}

Menu::SlotKind Menu::kind_of(i32 slot) const {
    if (kind_ == Kind::kInventory) {
        if (slot == menu_slot::kResult) return SlotKind::kResult;
        if (slot < menu_slot::kCraftEnd) return SlotKind::kCraft;
        if (slot < menu_slot::kArmorEnd) return SlotKind::kArmor;
        return slot == menu_slot::kOffhand ? SlotKind::kOffhand : SlotKind::kPlain;
    }
    if (crafter() && slot == inventory_base() + kInventorySlots) return SlotKind::kShown;
    if (slot >= inventory_base() || kind_ == Kind::kChest) return SlotKind::kPlain;
    if (kind_ == Kind::kAnvil) return slot == 2 ? SlotKind::kCombined : SlotKind::kCombine;
    if (kind_ == Kind::kBrewing) return slot < 3 ? SlotKind::kBottle : slot == 3 ? SlotKind::kReagent : SlotKind::kBrewFuel;
    if (kind_ == Kind::kLectern) return SlotKind::kBook;
    if (kind_ == Kind::kBeacon) return SlotKind::kPayment;
    if (kind_ == Kind::kEnchantment) return slot == 0 ? SlotKind::kEnchantItem : SlotKind::kLapis;
    if (kind_ == Kind::kMount) return slot < 2 ? SlotKind::kGear : SlotKind::kPlain;
    if (kind_ == Kind::kMerchant) return slot < 2 ? SlotKind::kTradeIn : SlotKind::kTradeOut;
    if (kind_ == Kind::kFurnace)
        return slot == static_cast<i32>(Furnace::kInput)  ? SlotKind::kInput
               : slot == static_cast<i32>(Furnace::kFuel) ? SlotKind::kFuel
                                                          : SlotKind::kOutput;
    if (station(kind_)) return slot == inventory_base() - 1 ? SlotKind::kStationOut : SlotKind::kStationIn;
    return slot == 0 ? SlotKind::kResult : SlotKind::kCraft;
}

ItemStack& Menu::at(i32 slot) {
    DCHECK(slot >= 0 && slot < slot_count());
    if (kind_ == Kind::kInventory) {
        if (slot >= menu_slot::kHotbarFirst)
            return inv.items[slot == menu_slot::kOffhand ? inv::kOffhand : static_cast<u32>(slot - menu_slot::kHotbarFirst)];
        if (slot >= menu_slot::kInvFirst) return inv.items[slot];
        if (slot >= menu_slot::kArmorFirst)
            return inv.items[inv::kHead - static_cast<u32>(slot - menu_slot::kArmorFirst)];  // 5..8 = 39..36
        return slot == menu_slot::kResult ? result_ : craft[slot - menu_slot::kCraftFirst];
    }
    if (const i32 k = slot - inventory_base(); k >= kInventorySlots)
        return shown_;
    else if (k >= 0)  // the inventory's 27, then the hotbar
        return inv.items[k < 27 ? 9 + k : k - 27];
    switch (kind_) {
        case Kind::kChest: return c_.chest[static_cast<u32>(slot) / Chest::kSlots][static_cast<u32>(slot) % Chest::kSlots];
        case Kind::kFurnace: return c_.furnace->items[slot];
        case Kind::kAnvil: return slot == 2 ? anvil_result_ : anvil_[slot];
        case Kind::kBrewing:
        case Kind::kLectern: return c_.chest[0][slot];
        case Kind::kBeacon: return table_[0];
        case Kind::kEnchantment: return table_[slot];
        case Kind::kMount: return slot < 2 ? c_.worn[gear_slot(slot)] : c_.chest[0][slot - 2];
        case Kind::kCrafting: return slot == 0 ? table_result_ : table_[slot - 1];
        default: return slot == inventory_base() - 1 ? table_result_ : table_[slot];  // a station: its inputs, its result
    }
}

i32 Menu::slot_of(u32 index) {
    if (index < inv::kHotbarSize) return menu_slot::kHotbarFirst + static_cast<i32>(index);
    if (index < inv::kItems) return static_cast<i32>(index);
    if (index <= inv::kHead) return menu_slot::kArmorFirst + static_cast<i32>(inv::kHead - index);
    return index == inv::kOffhand ? menu_slot::kOffhand : -1;
}

// (ArmorSlot, and BrewingStandMenu.PotionSlot: one to a slot.)
u32 Menu::slot_limit(i32 slot) const {
    const SlotKind kind = kind_of(slot);
    // (EnchantmentMenu's first slot: "getMaxStackSize() { return 1; }")
    return kind == SlotKind::kArmor || kind == SlotKind::kBottle || kind == SlotKind::kPayment ||
                   kind == SlotKind::kEnchantItem || kind == SlotKind::kGear
               ? 1
               : kContainerLimit;
}

u32 Menu::max_for(i32 slot, const ItemStack& s) const {
    // FurnaceFuelSlot: one empty bucket at a time (it is there to be filled by a wet sponge).
    if (kind_of(slot) == SlotKind::kFuel && s.item() == gen::item::kBucket) return 1;
    return std::min(slot_limit(slot), s.max_stack());
}

bool Menu::may_place(i32 slot, const ItemStack& s) const {
    switch (kind_of(slot)) {
        case SlotKind::kResult:
        case SlotKind::kShown:
        case SlotKind::kCombined:
        case SlotKind::kStationOut:
        case SlotKind::kTradeOut:
        case SlotKind::kOutput: return false;
        case SlotKind::kStationIn:
            switch (kind_) {
                case Kind::kLoom:
                    return slot == 0 ? item::is_banner(s) : slot == 1 ? item::is_loom_dye(s) : item::is_loom_pattern(s);
                case Kind::kGrindstone: return item::grindable(s);
                case Kind::kSmithing: return item::smithing_slot_takes(static_cast<u32>(slot), s);
                case Kind::kCartography:  // "has(MAP_ID)"; paper, an empty map, a pane of glass
                    if (slot == 0) return item::effective(s, item::component::kMapId).state == item::Patches::State::kSet;
                    return s.item() == gen::item::kPaper || s.item() == gen::item::kMap || s.item() == gen::item::kGlassPane;
                default: return true;  // the stonecutter's: a Slot
            }
        case SlotKind::kPlain:  // CrafterSlot.mayPlace: not into a slot that is shut
            // ShulkerBoxSlot.mayPlace: Item.canFitInsideContainerItems - which only a shulker box's item denies.
            if (shulker_ && kind_ == Kind::kChest && slot < inventory_base() && item::is_shulker_box(s.item())) return false;
            return !(crafter() && slot < inventory_base() && (c_.crafter->disabled >> slot & 1));
        // LivingEntity.isEquippableInSlot: the item's EQUIPPABLE names this slot and admits players.
        case SlotKind::kArmor: return s.equip_slot() == armor_slot(slot) && s.players_may_wear();
        case SlotKind::kGear:  // ...of the mount's
            return s.equip_slot() == gear_slot(slot) && (c_.mount_slots >> gear_slot(slot) & 1) && pickup::fits(s, c_.mount_type);
        case SlotKind::kFuel: return item::is_fuel(s) || s.item() == gen::item::kBucket;  // FurnaceFuelSlot
        case SlotKind::kPayment: return item::is_beacon_payment(s.item());                // BeaconMenu.PaymentSlot
        case SlotKind::kLapis: return s.item() == gen::item::kLapisLazuli;                // "itemStack.is(Items.LAPIS_LAZULI)"
        case SlotKind::kBottle: return item::potion_input(s);       // PotionSlot: PotionIngredient.isPotionInput
        case SlotKind::kReagent: return item::brewing_reagent(s);   // IngredientsSlot: RecipePropertySet.BREWING_REAGENTS
        case SlotKind::kBrewFuel: return item::is_brewing_fuel(s);  // FuelSlot: "itemStack.has(BREWING_FUEL)"
        default: return true;
    }
}

bool Menu::may_pickup(i32 slot, const Ctx& cx) const {
    if (kind_of(slot) == SlotKind::kShown) return false;
    if (kind_of(slot) == SlotKind::kTradeOut) return trade_pays();
    // AnvilMenu.mayPickup: "(player.hasInfiniteMaterials() || player.experienceLevel >= cost) && cost > 0"
    if (kind_of(slot) == SlotKind::kCombined) return (cx.creative || cx.level >= anvil_cost_) && anvil_cost_ > 0;
    if ((kind_of(slot) != SlotKind::kArmor && kind_of(slot) != SlotKind::kGear) || cx.creative) return true;
    // ArmorSlot: what carries an enchantment with the prevent_armor_change effect stays on. In
    // the vanilla data that is the curse of binding alone.
    const ItemStack& s = at(slot);
    if (!s.has_patch()) return true;
    const auto found = item::patches().find(s.patch(), item::component::kEnchantments);
    if (found.state != item::Patches::State::kSet) return true;
    Reader r(found.value);  // ItemEnchantments: count, then (enchantment, level)
    for (u32 n = r.varint(); n > 0 && r.ok; --n) {
        if (r.varint() == reg::enchantment::kBindingCurse) return false;
        r.varint();
    }
    return true;
}

// LivingEntity.onEquipItem, for the two kinds of slot that call it (armour, off hand).
void Menu::equip_hook(u32 slot, const ItemStack& old, const ItemStack& now, const Ctx& cx) {
    if (same_item_same_components(old, now)) return;
    if (now.equip_slot() == slot) cx.fx.push_back(Effect::equip_sound(now));
    // Player.doesEmitEquipEvent: "slot.getType() == HUMANOID_ARMOR"
    if (item::humanoid_armor(slot)) cx.fx.push_back(Effect::station(Effect::kEquipped, now.equip_slot() != item::kNoEquipSlot));
}

// Slot.set -> Container.setItem. Three containers do more than store the stack: a crafting grid
// tells its menu (TransientCraftingContainer), a furnace starts cooking anew, an anvil's two tell
// theirs (ItemCombinerMenu's SimpleContainer.setChanged).
void Menu::set(i32 slot, ItemStack s, const Ctx& cx) {
    switch (kind_of(slot)) {
        case SlotKind::kCraft:
            at(slot) = std::move(s);
            grid_changed(cx);
            break;
        case SlotKind::kCombine:
            at(slot) = std::move(s);
            anvil_changed(cx);
            break;
        case SlotKind::kInput:
        case SlotKind::kFuel:
        case SlotKind::kOutput: c_.furnace->set_item(static_cast<u32>(slot), std::move(s)); break;
        case SlotKind::kShown: break;
        case SlotKind::kGear: {
            const bool put_on = !s.empty();
            at(slot) = std::move(s);
            cx.fx.push_back(Effect::mount_gear(gear_slot(slot), put_on ? Effect::kGearOn : Effect::kGearOther));
            break;
        }
        case SlotKind::kStationIn:  // a SimpleContainer whose setChanged is the menu's slotsChanged
            at(slot) = std::move(s);
            station_changed(cx);
            break;
        case SlotKind::kEnchantItem:
        case SlotKind::kLapis:  // ...and EnchantmentMenu's
            at(slot) = std::move(s);
            enchant_changed(cx);
            break;
        // MerchantContainer.setItem, and Slot.set's "container.setChanged()" behind it: of a payment both work the result out,
        // which comes to the same; of the result that is put there the second does, which makes it what it was.
        case SlotKind::kTradeIn:
        case SlotKind::kTradeOut:
            at(slot) = std::move(s);
            trade_changed(cx);
            break;
        case SlotKind::kStationOut:
            at(slot) = std::move(s);
            // Slot.set ends in container.setChanged(), and two result containers tell their menus: a smithing
            // table's (which makes nothing anew of that, but looks whether its three make nothing) and a
            // cartography table's (which does all it does for an input).
            if (kind_ == Kind::kSmithing)
                data_ = !table_[0].empty() && !table_[1].empty() && !table_[2].empty() && table_result_.empty();
            else if (kind_ == Kind::kCartography)
                cartography_changed(cx);
            break;
        default:
            // CrafterBlockEntity.setItem: a stack that is put into a slot that was shut opens it.
            if (crafter() && slot < inventory_base()) c_.crafter->disabled &= static_cast<u16>(~(1u << slot));
            at(slot) = std::move(s);
    }
}

void Menu::set_by_player(i32 slot, ItemStack s, const Ctx& cx) {
    if (const SlotKind kind = kind_of(slot); kind == SlotKind::kArmor)
        equip_hook(armor_slot(slot), at(slot), s, cx);
    else if (kind == SlotKind::kOffhand)
        equip_hook(equip::kOffhand, at(slot), s, cx);
    set(slot, std::move(s), cx);
}

// Slot.remove -> Container.removeItem
ItemStack Menu::remove(i32 slot, u32 amount, const Ctx& cx) {
    ItemStack& in = at(slot);
    const SlotKind kind = kind_of(slot);
    if (kind == SlotKind::kShown) return {};
    // Of the slots that count what is taken: "removeCount = removeCount + Math.min(amount, getItem().getCount())" - what was
    // asked for, however much of it comes (half of four planks, or the one that the drop key asks for: all four, of which so many
    // are counted).
    if (counts_taken(kind)) remove_count_ += std::min(amount, in.count());
    // ResultContainer.removeItem: all of it, whatever was asked. (A loom's is a SimpleContainer, of results of one.)
    // (MerchantContainer.removeItem: "if (slot == 2 && !itemStack.isEmpty()) removeItem(itemStacks, slot, itemStack.getCount())")
    if (kind == SlotKind::kResult || kind == SlotKind::kCombined || kind == SlotKind::kStationOut || kind == SlotKind::kTradeOut)
        return in.take();
    ItemStack taken = in.split(amount);
    if (kind == SlotKind::kCraft && !taken.empty()) grid_changed(cx);         // TransientCraftingContainer.removeItem
    if (kind == SlotKind::kCombine && !taken.empty()) anvil_changed(cx);      // SimpleContainer.removeItem: setChanged
    if (kind == SlotKind::kStationIn && !taken.empty()) station_changed(cx);  // ...of a station's inputs as well
    if ((kind == SlotKind::kEnchantItem || kind == SlotKind::kLapis) && !taken.empty()) enchant_changed(cx);
    if (kind == SlotKind::kTradeIn && !taken.empty()) trade_changed(cx);
    if (kind == SlotKind::kGear && !taken.empty()) cx.fx.push_back(Effect::mount_gear(gear_slot(slot), Effect::kGearOther));
    return taken;
}

bool Menu::try_remove(i32 slot, u32 amount, u32 max_amount, const Ctx& cx, ItemStack& taken) {
    if (!may_pickup(slot, cx)) return false;
    // allowModification: a slot that cannot take its own stack back is all or nothing.
    if (!(may_pickup(slot, cx) && may_place(slot, at(slot))) && max_amount < at(slot).count()) return false;
    taken = remove(slot, std::min(amount, max_amount), cx);
    if (taken.empty()) return false;
    if (at(slot).empty()) {  // setByPlayer(EMPTY, taken): what left the slot is what was "taken off"
        if (const SlotKind kind = kind_of(slot); kind == SlotKind::kArmor)
            equip_hook(armor_slot(slot), taken, {}, cx);
        else if (kind == SlotKind::kOffhand)
            equip_hook(equip::kOffhand, taken, {}, cx);
        else if (kind == SlotKind::kGear)
            cx.fx.push_back(Effect::mount_gear(gear_slot(slot), Effect::kGearOff));
        set(slot, {}, cx);
    }
    return true;
}

ItemStack Menu::safe_take(i32 slot, u32 amount, u32 max_amount, const Ctx& cx) {
    ItemStack taken;
    if (!try_remove(slot, amount, max_amount, cx, taken)) return {};
    taken_out(slot, cx, taken, &taken);
    return taken;
}

// ResultSlot.checkTakeAchievements: "if (removeCount > 0) carried.onCraftedBy(player, removeCount)" - and those of a furnace's
// and a merchant's do not ask whether there were any.
void Menu::check_take(SlotKind kind, const ItemStack& picked, const Ctx& cx) {
    if (kind != SlotKind::kResult || remove_count_ > 0) cx.fx.push_back(Effect::crafted(picked.item(), remove_count_));
    remove_count_ = 0;
}

// Slot.onTake, whole: what is counted and told of what was taken - which each of vanilla's does first - and then what becomes of
// what it was made of (on_take). What is made is counted (ITEM_CRAFTED) where vanilla's slot says so: not of an anvil's, a
// loom's, a grindstone's or a cartography table's.
void Menu::taken_out(i32 slot, const Ctx& cx, const ItemStack& picked, ItemStack* taken) {
    const SlotKind kind = kind_of(slot);
    if (counts_taken(kind)) {
        check_take(kind, picked, cx);
    } else if (kind == SlotKind::kStationOut && (kind_ == Kind::kSmithing || kind_ == Kind::kStonecutter)) {
        // SmithingMenu.onTake, StonecutterMenu$2.onTake: "carried.onCraftedBy(player, carried.getCount())" - which, of a stack
        // that a shift-click has moved away whole by now, is none of air.
        cx.fx.push_back(Effect::crafted(picked.item(), picked.count()));
    } else if (kind == SlotKind::kBottle &&
               item::effective(picked, item::component::kPotionContents).state == item::Patches::State::kSet) {
        // "potionContents = carried.get(POTION_CONTENTS); if (potionContents != null && player instanceof ServerPlayer) ..."
        const item::PotionFacts potion = item::potion_facts(picked);
        cx.fx.push_back(Effect::station(Effect::kPotionTaken, potion.some ? potion.potion + 1 : 0));
    }
    on_take(slot, cx, taken);
}

// CraftingMenu.slotChangedCraftingGrid (InventoryMenu.slotsChanged calls the same): what the
// grid makes now goes into the result slot, and to the client at once - not with the next
// synchronisation, and once per change of the grid: taking a result off three ingredients is
// three of these.
void Menu::grid_changed(const Ctx& cx, u32 hint) {
    const bool table = kind_ == Kind::kCrafting;
    if (UNLIKELY(table && placing_)) return;  // CraftingMenu.slotsChanged: "if (!this.placingRecipe)"
    works(table ? table_ : craft, table ? 9 : 4);
    u32 recipe = item::kNoRecipe;
    const u64 before = item::recipe_steps;
    ItemStack made = table ? item::craft(table_, 3, 3, cx.w, &recipe, hint) : item::craft(craft, 2, 2, cx.w, &recipe);
    looked(before);
    // "if (resultSlots.setRecipeUsed(serverPlayer, recipeHolder))": where only what one knows can be made, the rest makes
    // nothing.
    if (recipe != item::kNoRecipe) {
        if (cx.w && cx.w->may_make &&
            !cx.w->may_make(cx.w->game, cx.w->player, recipe_number(item::RecipeTable::kCrafting, recipe)))
            made = {};
        else
            used_[table] = recipe;
    }
    (table ? table_result_ : result_) = made;
    remote_is(0, made);
    cx.fx.push_back(Effect::set_slot(container_id(), next_state_id(), std::move(made)));
}

// (The menu whose state id counts, and whose copy of the result is what the client now holds, is
// the player's own, as in set_creative.)
void Menu::own_grid_changed(const Ctx& cx) {
    const Kind was = kind_;
    kind_ = Kind::kInventory;
    grid_changed(cx);
    kind_ = was;
}

// Slot.onTake. Only a crafting result does anything (ResultSlot.onTake): one of every
// ingredient is used up, and what an ingredient leaves behind (a bucket) takes its place - or
// goes to the inventory when the cell still holds something else.
//
// What was made by a recipe says so before anything is used up (checkTakeAchievements, SmithingMenu's and the stonecutter's
// onTake: awardUsedRecipes). Where a shift-click takes it vanilla says it twice, from onQuickCraft and from onTake: the second
// time the recipe is no longer the one that is used ("this.setRecipeUsed(null)") - or it is special, which is learnt by nobody,
// and the same grid is asked the same.
//
// A furnace's result hands out the experience its recipes have earned (FurnaceResultSlot.onTake
// and onQuickCraft: checkTakeAchievements) - whatever was taken, and however little of it.
void Menu::follow_recipes(const Renumbering& to) {
    used_[0] = to.row(item::RecipeTable::kCrafting, used_[0]);
    switch (kind_) {
        case Kind::kCrafting: used_[1] = to.row(item::RecipeTable::kCrafting, used_[1]); break;
        case Kind::kStonecutter: used_[1] = to.row(item::RecipeTable::kStonecutting, used_[1]); break;
        case Kind::kSmithing: used_[1] = to.row(item::RecipeTable::kSmithing, used_[1]); break;
        default: break;
    }
}

void Menu::award_used(item::RecipeTable table, std::span<const ItemStack> items, const Ctx& cx) {
    const u32 row = std::exchange(used_[kind_ != Kind::kInventory], item::kNoRecipe);
    if (row == item::kNoRecipe) return;
    cx.fx.push_back({Effect::kRecipeUsed, false, false, static_cast<u8>(items.size()), recipe_number(table, row), {}});
    for (const ItemStack& s : items) cx.fx.push_back({Effect::kRecipeItem, false, false, 0, 0, s});
}

void Menu::on_take(i32 slot, const Ctx& cx, ItemStack* taken) {
    if (kind_of(slot) == SlotKind::kOutput) cx.fx.push_back(Effect::furnace_taken());
    if (kind_of(slot) == SlotKind::kCombined) return anvil_taken(cx);  // ItemCombinerMenu's result slot: its menu's onTake
    if (kind_of(slot) == SlotKind::kTradeOut) return trade_taken(cx, taken);
    if (kind_of(slot) == SlotKind::kStationOut) {
        // One of an input: Slot.remove(1), whose container says that it changed.
        const auto use = [&](u32 k) {
            if (table_[k].empty()) return false;
            table_[k].shrink(1);
            if (table_[k].empty()) table_[k] = {};
            station_changed(cx);
            return true;
        };
        switch (kind_) {
            case Kind::kStonecutter:
                award_used(item::RecipeTable::kStonecutting, {table_, 1}, cx);
                // "if (!inputSlot.remove(1).isEmpty()) setupResultSlot(selectedRecipeIndex.get())"
                if (use(0)) stonecutter_result();
                cx.fx.push_back(Effect::station(Effect::kTakeSound, gen::sound::kUiStonecutterTakeResult));
                break;
            case Kind::kLoom:
                use(0);
                use(1);
                if (table_[0].empty() || table_[1].empty()) data_ = -1;
                cx.fx.push_back(Effect::station(Effect::kTakeSound, gen::sound::kUiLoomTakeResult));
                break;
            case Kind::kGrindstone:
                // (the experience is counted before the two are taken away: "repairSlots.setItem(i, EMPTY)"; of both together no
                // less than nought: getExperienceAmount)
                cx.fx.push_back(
                    Effect::station(Effect::kGrindstoneTaken,
                                    static_cast<u32>(std::max(
                                        java_add(item::grind_experience(table_[0]), item::grind_experience(table_[1])), 0))));
                table_[0] = {};
                station_changed(cx);
                table_[1] = {};
                station_changed(cx);
                break;
            case Kind::kSmithing:  // shrinkStackInSlot of the three
                award_used(item::RecipeTable::kSmithing, {table_, 3}, cx);
                for (u32 k = 0; k < 3; ++k) use(k);
                cx.fx.push_back(Effect::station(Effect::kLevelEvent, 1044));
                break;
            default:  // the cartography table
                use(0);
                use(1);
                if (taken && cx.w) cx.w->crafted(cx.w->game, *taken);
                cx.fx.push_back(Effect::station(Effect::kTakeSound, gen::sound::kUiCartographyTableTakeResult));
                break;
        }
        return;
    }
    if (kind_of(slot) != SlotKind::kResult) return;
    // ResultSlot.checkTakeAchievements: "carried.onCraftedBy(player, removeCount)" - a map that was made larger becomes
    // that map. (It is counted by now: check_take.) Then the recipe it was made by: awardUsedRecipes.
    if (taken && !taken->empty() && cx.w) cx.w->crafted(cx.w->game, *taken);
    const bool table = kind_ == Kind::kCrafting;
    ItemStack* grid = table ? table_ : craft;
    const u32 side = table ? 3 : 2, n = side * side;
    award_used(item::RecipeTable::kCrafting, {grid, n}, cx);
    // getRemainingItems(input) - of the recipe the grid makes, looked up again - is asked before anything is removed.
    works(grid, n);
    u32 recipe = item::kNoRecipe;
    const u64 before = item::recipe_steps;
    item::craft(grid, side, side, cx.w, &recipe);
    looked(before);
    ItemStack remainder[9];
    item::remaining(grid, side, side, recipe, remainder);
    // In the order of the positioned input: row by row. (Cells outside it are empty.)
    for (u32 k = 0; k < n; ++k) {
        ItemStack& cell = grid[k];
        if (!cell.empty()) {  // craftSlots.removeItem(slot, 1)
            cell.shrink(1);
            if (cell.empty()) cell = {};
            grid_changed(cx);
        }
        ItemStack& left = remainder[k];
        if (left.empty()) continue;
        if (cell.empty()) {
            cell = std::move(left);
            grid_changed(cx);
        } else if (same_item_same_components(cell, left)) {  // "replacement.grow(itemStack.getCount())"
            cell.grow(left.count());
            grid_changed(cx);
        } else if (!inv.add(-1, left, cx.creative)) {
            cx.fx.push_back(Effect::drop(std::move(left), false, true));
        }
    }
}

ItemStack Menu::safe_insert(i32 slot, ItemStack input, u32 amount, const Ctx& cx) {
    if (input.empty() || !may_place(slot, input)) return input;
    ItemStack& in = at(slot);
    const u32 room = max_for(slot, input) - std::min(in.count(), max_for(slot, input));
    const u32 n = std::min({amount, input.count(), room});
    if (n == 0) return input;
    if (in.empty()) {
        set_by_player(slot, input.split(n), cx);
    } else if (same_item_same_components(in, input)) {
        input.shrink(n);
        ItemStack grown = in.with_count(in.count() + n);
        set_by_player(slot, std::move(grown), cx);
    }
    return input;
}

bool Menu::quick_replace(i32 slot, const ItemStack& s) const {
    const ItemStack& in = at(slot);
    return in.empty() || (same_item_same_components(s, in) && in.count() <= s.max_stack());
}

// ---------------------------------------------------------------------------- clicks

bool Menu::move_to(ItemStack& stack, i32 first, i32 end, bool backwards, const Ctx& cx) {
    bool changed = false;
    const i32 step = backwards ? -1 : 1, begin = backwards ? end - 1 : first;
    const auto inside = [&](i32 slot) { return backwards ? slot >= first : slot < end; };
    if (stack.stackable()) {  // first onto stacks of the same thing...
        for (i32 dest = begin; !stack.empty() && inside(dest); dest += step) {
            ItemStack& target = at(dest);
            if (target.empty() || !same_item_same_components(stack, target)) continue;
            const u32 total = target.count() + stack.count(), max = max_for(dest, target);
            bool grew = false;
            if (total <= max) {
                stack.set_count(0);
                target.set_count(total);
                grew = true;
            } else if (target.count() < max) {
                stack.shrink(max - target.count());
                target.set_count(max);
                grew = true;
            }
            changed |= grew;
            // "target.setChanged()": which only an anvil's two slots and a station's inputs hear (a crafting grid's
            // setChanged does nothing).
            if (grew && kind_of(dest) == SlotKind::kCombine) anvil_changed(cx);
            if (grew && kind_of(dest) == SlotKind::kStationIn) station_changed(cx);
            if (grew && (kind_of(dest) == SlotKind::kEnchantItem || kind_of(dest) == SlotKind::kLapis)) enchant_changed(cx);
        }
    }
    if (!stack.empty()) {  // ...then into the first empty slot that takes it
        for (i32 dest = begin; inside(dest); dest += step) {
            if (!at(dest).empty() || !may_place(dest, stack)) continue;
            set_by_player(dest, stack.split(std::min(stack.count(), max_for(dest, stack))), cx);
            changed = true;
            break;
        }
    }
    return changed;
}

// quickMoveStack of InventoryMenu, ChestMenu, AbstractFurnaceMenu, CraftingMenu and ItemCombinerMenu: where a
// shift-click sends the stack of a slot. What it returns only tells the caller whether to try
// again (a crafting result refills).
ItemStack Menu::quick_move(i32 slot, const Ctx& cx) {
    using namespace menu_slot;
    ItemStack& stack = at(slot);
    if (stack.empty()) return {};
    const ItemStack clicked = stack;
    const i32 base = inventory_base(), hotbar = base + 27, end = base + kInventorySlots;
    bool moved;
    switch (kind_) {
        case Kind::kInventory: {
            // LivingEntity.getEquipmentSlotForItem: where its EQUIPPABLE says it goes, the main hand otherwise.
            const u32 wear = clicked.equip_slot() == item::kNoEquipSlot ? equip::kMainhand : clicked.equip_slot();
            if (slot == kResult) {
                moved = move_to(stack, kInvFirst, kHotbarEnd, true, cx);
            } else if (slot < kArmorEnd) {  // out of the crafting grid or off the body: anywhere
                moved = move_to(stack, kInvFirst, kHotbarEnd, false, cx);
            } else if (item::humanoid_armor(wear) && at(kArmorEnd - 1 - static_cast<i32>(wear - equip::kFeet)).empty()) {
                const i32 to = kArmorEnd - 1 - static_cast<i32>(wear - equip::kFeet);  // 8 - EquipmentSlot.getIndex()
                moved = move_to(stack, to, to + 1, false, cx);
            } else if (wear == equip::kOffhand && at(kOffhand).empty()) {
                moved = move_to(stack, kOffhand, kOffhand + 1, false, cx);
            } else if (slot < kInvEnd) {
                moved = move_to(stack, kHotbarFirst, kHotbarEnd, false, cx);
            } else if (slot < kHotbarEnd) {
                moved = move_to(stack, kInvFirst, kInvEnd, false, cx);
            } else {
                moved = move_to(stack, kInvFirst, kHotbarEnd, false, cx);
            }
            break;
        }
        case Kind::kChest:  // between the chest and the inventory
            moved = slot < base ? move_to(stack, base, end, true, cx) : move_to(stack, 0, base, false, cx);
            break;
        case Kind::kFurnace:
            if (slot == static_cast<i32>(Furnace::kResult))
                moved = move_to(stack, base, end, true, cx);
            else if (slot < base)
                moved = move_to(stack, base, end, false, cx);
            else if (item::cookable(c_.furnace->type,
                                    stack))  // canSmelt: RecipePropertySet.FURNACE_INPUT, or the smoker's, or the blast furnace's
                moved = move_to(stack, 0, 1, false, cx);
            else if (item::is_fuel(stack))
                moved = move_to(stack, 1, 2, false, cx);
            else if (slot < hotbar)
                moved = move_to(stack, hotbar, end, false, cx);
            else
                moved = move_to(stack, base, hotbar, false, cx);
            break;
        case Kind::kBrewing: {
            // BrewingStandMenu.quickMoveStack: out of the stand into the inventory, from its far end; into the
            // stand as fuel, as a reagent, as a bottle - by what the stack is, in that order - else to the other
            // half of the inventory. What went into the fuel slot ends the move there ("return ItemStack.EMPTY").
            bool fueled = false;
            if (slot < base) {
                moved = move_to(stack, base, end, true, cx);
            } else if (item::is_brewing_fuel(clicked)) {
                fueled = move_to(stack, 4, 5, false, cx);
                moved = fueled || !item::brewing_reagent(stack) || move_to(stack, 3, 4, false, cx);
            } else if (item::brewing_reagent(stack)) {
                moved = move_to(stack, 3, 4, false, cx);
            } else if (item::potion_input(clicked)) {
                moved = move_to(stack, 0, 3, false, cx);
            } else if (slot < hotbar) {
                moved = move_to(stack, hotbar, end, false, cx);
            } else {
                moved = move_to(stack, base, hotbar, false, cx);
            }
            if (fueled) {
                if (at(slot).empty()) at(slot) = {};
                return {};
            }
            break;
        }
        case Kind::kBeacon:  // BeaconMenu.quickMoveStack: the payment out; one item that pays in, where none is
            if (slot == 0)
                moved = move_to(stack, 1, end, true, cx);
            else if (table_[0].empty() && may_place(0, stack) && stack.count() == 1)
                moved = move_to(stack, 0, 1, false, cx);
            else if (slot < hotbar)
                moved = move_to(stack, hotbar, end, false, cx);
            else
                moved = move_to(stack, 1, hotbar, false, cx);
            break;
        case Kind::kEnchantment:
            // EnchantmentMenu.quickMoveStack: its two out into the inventory from the far end; lapis onto the lapis;
            // anything else one at a time onto the table, where nothing lies - and nowhere else.
            if (slot < 2) {
                moved = move_to(stack, base, end, true, cx);
            } else if (stack.item() == gen::item::kLapisLazuli) {
                moved = move_to(stack, 1, 2, true, cx);
            } else if (table_[0].empty() && may_place(0, stack)) {
                ItemStack single = stack.with_count(1);
                stack.shrink(1);
                set_by_player(0, std::move(single), cx);
                moved = true;
            } else {
                moved = false;
            }
            break;
        case Kind::kMount: {
            // AbstractMountInventoryMenu.quickMoveStack: what it wears and carries into the inventory, from the far end; what it
            // may wear, and has nothing in the place of, onto it - and nowhere else; anything else into its chest, and what
            // that has no room for to the other half of the inventory, which ends the move ("return ItemStack.EMPTY").
            if (slot < base) {
                moved = move_to(stack, base, end, true, cx);
            } else if (may_place(1, stack) && at(1).empty()) {
                moved = move_to(stack, 1, 2, false, cx);
            } else if (may_place(0, stack) && at(0).empty()) {
                moved = move_to(stack, 0, 1, false, cx);
            } else {
                moved = base > 2 && move_to(stack, 2, base, false, cx);
                if (!moved) {
                    slot < hotbar ? move_to(stack, hotbar, end, false, cx) : move_to(stack, base, hotbar, false, cx);
                    if (at(slot).empty()) at(slot) = {};
                    return {};
                }
            }
            if (!moved) return {};
            if (at(slot).empty()) set(slot, {}, cx);  // "slot.setByPlayer(ItemStack.EMPTY)": a gear slot hears of it
            return clicked;                           // (whatever is left of it: "return clicked")
        }
        case Kind::kMerchant:
            // MerchantMenu.quickMoveStack: what is bought into the inventory from its far end, what is paid with from its near
            // one; of the inventory to its other half - nothing goes onto the counter by itself. (playTradeSound is a
            // Level.playLocalSound, which on a server does nothing.)
            if (slot == 2)
                moved = move_to(stack, base, end, true, cx);
            else if (slot < 2)
                moved = move_to(stack, base, end, false, cx);
            else if (slot < hotbar)
                moved = move_to(stack, hotbar, end, false, cx);
            else
                moved = move_to(stack, base, hotbar, false, cx);
            break;
        case Kind::kAnvil:  // ItemCombinerMenu: the result and what is on the anvil into the inventory, the rest onto it
            if (slot == 2)
                moved = move_to(stack, base, end, true, cx);
            else if (slot < 2)
                moved = move_to(stack, base, end, false, cx);
            else  // ("canMoveIntoInputSlots": anything - what is behind that in vanilla is never reached)
                moved = move_to(stack, 0, 2, false, cx);
            break;
        case Kind::kCrafting:
            if (slot == 0) {
                // CraftingMenu.quickMoveStack: "stack.getItem().onCraftedBy(stack, player)" before it moves (a map
                // that was made larger becomes that map). InventoryMenu's does not: its grid makes no such map.
                if (cx.w) cx.w->crafted(cx.w->game, stack);
                moved = move_to(stack, base, end, true, cx);
                // "slot.onQuickCraft(stack, clicked)": ResultSlot.checkTakeAchievements(clicked) - the copy made
                // before, which is marked still: a map made larger is made once more, of the copy that is thrown away.
                if (moved && cx.w) {
                    ItemStack copy = clicked;
                    cx.w->crafted(cx.w->game, copy);
                }
            } else if (slot < base)
                moved = move_to(stack, base, end, false, cx);
            else  // into the grid first, then to the other half of the inventory
                moved = move_to(stack, 1, base, false, cx) ||
                        (slot < hotbar ? move_to(stack, hotbar, end, false, cx) : move_to(stack, base, hotbar, false, cx));
            break;
        default: {  // a station: its result and its inputs go to the inventory, and what it takes goes to it
            const auto halves = [&] {
                return slot < hotbar ? move_to(stack, hotbar, end, false, cx) : move_to(stack, base, hotbar, false, cx);
            };
            if (slot == base - 1) {
                // CartographyTableMenu: "stack.getItem().onCraftedBy(stack, player)" before anything moves
                if (kind_ == Kind::kCartography && cx.w) cx.w->crafted(cx.w->game, stack);
                moved = move_to(stack, base, end, true, cx);
            } else if (slot < base) {
                moved = move_to(stack, base, end, false, cx);
            } else if (kind_ == Kind::kStonecutter) {
                moved =
                    item::stonecut_accepts(stack, &item::tables_of(listed_by(cx))) ? move_to(stack, 0, 1, false, cx) : halves();
            } else if (kind_ == Kind::kLoom) {
                moved = item::is_banner(stack)         ? move_to(stack, 0, 1, false, cx)
                        : item::is_loom_dye(stack)     ? move_to(stack, 1, 2, false, cx)
                        : item::is_loom_pattern(stack) ? move_to(stack, 2, 3, false, cx)
                                                       : halves();
            } else if (kind_ == Kind::kGrindstone) {
                moved = table_[0].empty() || table_[1].empty() ? move_to(stack, 0, 2, false, cx) : halves();
            } else if (kind_ == Kind::kSmithing) {
                // SmithingMenu.canMoveIntoInputSlots: one of its three takes the stack and is empty
                bool fits = false;
                for (u32 k = 0; k < 3; ++k) fits |= item::smithing_slot_takes(k, stack) && table_[k].empty();
                moved = fits ? move_to(stack, 0, 3, false, cx) : halves();
            } else {  // the cartography table
                moved = may_place(0, stack)   ? move_to(stack, 0, 1, false, cx)
                        : may_place(1, stack) ? move_to(stack, 1, 2, false, cx)
                                              : halves();
            }
            break;
        }
    }
    if (!moved) return {};
    // What is left of the stack that was clicked - counted here: a cartography table that is told its result is
    // gone makes it anew of what it still holds, where the stack lay (and vanilla goes on asking the stack).
    const u32 left = at(slot).count();
    // "slot.onQuickCraft(stack, clicked)": "count = original.getCount() - picked.getCount(); if (count > 0)
    // onQuickCraft(original, count)" - of the slots that count, as many more, and checkTakeAchievements(clicked).
    if (counts_taken(kind_of(slot)) && left < clicked.count()) {
        remove_count_ += clicked.count() - left;
        check_take(kind_of(slot), clicked, cx);
    }
    if (left == 0) {  // setByPlayer(EMPTY, clicked)
        if (const SlotKind kind = kind_of(slot); kind == SlotKind::kArmor)
            equip_hook(armor_slot(slot), clicked, {}, cx);
        else if (kind == SlotKind::kOffhand)
            equip_hook(equip::kOffhand, clicked, {}, cx);
        set(slot, {}, cx);
    } else if (kind_of(slot) == SlotKind::kCombine) {
        anvil_changed(cx);  // "slot.setChanged()"
    } else if (kind_of(slot) == SlotKind::kStationIn) {
        station_changed(cx);  // "slot.setChanged()"
    } else if (kind_of(slot) == SlotKind::kEnchantItem || kind_of(slot) == SlotKind::kLapis) {
        enchant_changed(cx);
    } else if (kind_of(slot) == SlotKind::kTradeIn || kind_of(slot) == SlotKind::kTradeOut) {
        // (Of what is bought and does not all fit: the rest is gone, for the result is made anew over it - as in vanilla.)
        trade_changed(cx);
    }
    if (kind_ == Kind::kChest) return clicked;
    if (left == clicked.count()) return {};
    // slot.onTake(player, stack). For a crafting result that uses up the ingredients and puts
    // the next result into the slot; what the inventory had no room for is thrown out.
    // (...and so is what a stonecutter's result had no room for: "player.drop(stack, false)")
    const bool result =
        kind_of(slot) == SlotKind::kResult || (kind_ == Kind::kStonecutter && kind_of(slot) == SlotKind::kStationOut);
    ItemStack rest = result ? at(slot).take() : ItemStack();
    // (BrewingStandMenu.quickMoveStack: "slot.onTake(player, clicked)" - the others' is what is left of the stack: air, mostly.
    // A cartography table's was crafted before it moved.)
    const ItemStack carried_off = result ? rest : clicked.with_count(kind_ == Kind::kBrewing ? clicked.count() : left);
    taken_out(slot, cx, carried_off, result ? &rest : nullptr);
    if (result && !rest.empty()) cx.fx.push_back(Effect::drop(std::move(rest), false, true));
    return clicked;
}

bool Menu::click(i32 slot, i32 button, u32 input, const Ctx& cx) {
    using C = sb::ContainerClick;
    c_ = cx.c;
    // A lectern's one slot is no slot of its screen: no client that is vanilla's clicks it, and what a click
    // would do there (Container.setItem of LecternBlockEntity's bookAccess does nothing: a stack put there is
    // gone) is nothing anybody is owed. The book leaves by the button (Game::on_container_button).
    if (kind_ == Kind::kLectern) return true;
    const i32 size = slot_count();
    DCHECK(slot < size);  // handleContainerClick: isValidSlotIndex

    if (input == C::kQuickCraft) {
        Sync& q = sync();
        const u8 expected = q.quickcraft_status;
        q.quickcraft_status = static_cast<u8>(button & 3);  // getQuickcraftHeader: 0 start, 1 add a slot, 2 end
        const u32 n = static_cast<u32>(std::popcount(q.quickcraft_slots[0]) + std::popcount(q.quickcraft_slots[1]));
        if ((expected != 1 || q.quickcraft_status != 2) && expected != q.quickcraft_status) {
            reset_quickcraft();
        } else if (carried.empty()) {
            reset_quickcraft();
        } else if (q.quickcraft_status == 0) {
            q.quickcraft_type = static_cast<i8>((button >> 2) & 3);  // 0 spread evenly, 1 one each, 2 a full stack each
            if (q.quickcraft_type == 0 || q.quickcraft_type == 1 || (q.quickcraft_type == 2 && cx.creative)) {
                q.quickcraft_status = 1;
                q.quickcraft_slots[0] = q.quickcraft_slots[1] = 0;
            } else {
                reset_quickcraft();
            }
        } else if (q.quickcraft_status == 1) {
            if (slot < 0) return false;  // vanilla indexes its slot list with it
            if (quick_replace(slot, carried) && may_place(slot, carried) && (q.quickcraft_type == 2 || carried.count() > n))
                q.quickcraft_slots[slot >> 6] |= 1ull << (slot & 63);
        } else if (q.quickcraft_status == 2) {
            if (n == 1) {  // a drag over one slot is a click on it
                const i32 only = q.quickcraft_slots[0] ? std::countr_zero(q.quickcraft_slots[0])
                                                       : 64 + std::countr_zero(q.quickcraft_slots[1]);
                const i32 type = q.quickcraft_type;
                reset_quickcraft();
                return click(only, type, C::kPickup, cx);
            }
            if (n > 1) {
                ItemStack source = carried;
                if (source.empty()) {
                    reset_quickcraft();
                    return true;
                }
                i32 remaining = static_cast<i32>(carried.count());
                for (i32 to = 0; to < size; ++to) {
                    if (!((q.quickcraft_slots[to >> 6] >> (to & 63)) & 1)) continue;
                    if (!(quick_replace(to, carried) && may_place(to, carried) &&
                          (q.quickcraft_type == 2 || carried.count() >= n)))
                        continue;
                    const u32 held = at(to).count();
                    // getQuickCraftPlaceCount
                    const u32 each = q.quickcraft_type == 0   ? source.count() / n
                                     : q.quickcraft_type == 1 ? 1
                                                              : source.max_stack();
                    const u32 now = std::min(each + held, std::min(source.max_stack(), max_for(to, source)));
                    remaining -= static_cast<i32>(now) - static_cast<i32>(held);
                    set_by_player(to, source.with_count(now), cx);
                }
                source.set_count(static_cast<u32>(std::max(remaining, 0)));
                carried = std::move(source);
            }
            reset_quickcraft();
        } else {
            reset_quickcraft();
        }
        return true;
    }
    if (sync().quickcraft_status != 0) {
        reset_quickcraft();
        return true;
    }

    if ((input == C::kPickup || input == C::kQuickMove) && (button == 0 || button == 1)) {
        const bool primary = button == 0;  // ClickAction.PRIMARY
        if (slot == menu_slot::kOutside) {
            if (carried.empty()) return true;
            ItemStack out = primary ? carried.take() : carried.split(1);
            cx.fx.push_back(Effect::drop(std::move(out), true, true));
        } else if (input == C::kQuickMove) {
            if (slot < 0 || !may_pickup(slot, cx)) return true;
            // As long as the slot keeps yielding the same item (it only would for a crafting result).
            ItemStack moved = quick_move(slot, cx);
            while (!moved.empty() && same_item(at(slot), moved) && !too_long()) moved = quick_move(slot, cx);
        } else {
            if (slot < 0) return true;
            // tryItemClickBehaviourOverride: with a bundle, or on one, a click is another thing (server/items/bundles.cpp)
            if (UNLIKELY(is_bundle(carried) || is_bundle(at(slot))) && bundle_click(slot, primary, cx)) return true;
            ItemStack& clicked = at(slot);
            const u32 put = primary ? carried.count() : 1;  // what a click with something on the cursor puts down
            if (clicked.empty()) {
                if (!carried.empty()) carried = safe_insert(slot, std::move(carried), put, cx);
            } else if (may_pickup(slot, cx)) {
                if (carried.empty()) {  // take all of it, or the larger half
                    const u32 amount = primary ? clicked.count() : (clicked.count() + 1) / 2;
                    ItemStack taken;
                    if (try_remove(slot, amount, kNoLimit, cx, taken)) {
                        carried = std::move(taken);
                        taken_out(slot, cx, carried, &carried);
                    }
                } else if (may_place(slot, carried)) {
                    if (same_item_same_components(clicked, carried)) {
                        carried = safe_insert(slot, std::move(carried), put, cx);
                    } else if (carried.count() <= max_for(slot, carried)) {  // trade places
                        ItemStack was = clicked;
                        moved_whole(clicked);
                        set_by_player(slot, std::move(carried), cx);
                        carried = std::move(was);
                    }
                } else if (same_item_same_components(clicked, carried)) {  // a slot that only gives: top up the cursor
                    const u32 amount = clicked.count(),
                              room = carried.max_stack() - std::min(carried.count(), carried.max_stack());
                    ItemStack taken;
                    if (try_remove(slot, amount, room, cx, taken)) {
                        carried.grow(taken.count());
                        taken_out(slot, cx, taken);
                    }
                }
            }
        }
        return true;
    }

    if (input == C::kSwap &&
        ((button >= 0 && button < static_cast<i32>(inv::kHotbarSize)) || button == static_cast<i32>(inv::kOffhand))) {
        if (slot < 0) return false;  // vanilla indexes its slot list with it
        ItemStack& source = inv.items[button];
        ItemStack& target = at(slot);
        if (source.empty() && target.empty()) return true;
        if (&source == &target) return true;  // the key of the very slot under the cursor: nothing moves
        if (source.empty()) {
            if (!may_pickup(slot, cx)) return true;
            ItemStack taken = target;
            moved_whole(target);
            set_by_player(slot, {}, cx);
            source = std::move(taken);
            if (kind_of(slot) == SlotKind::kResult)
                remove_count_ += source.count();  // ResultSlot.onSwapCraft (no other slot's does)
            taken_out(slot, cx, source, &source);
        } else if (target.empty()) {
            if (!may_place(slot, source)) return true;
            const u32 max = max_for(slot, source);
            if (source.count() > max) {
                set_by_player(slot, source.split(max), cx);
            } else {
                moved_whole(source);
                set_by_player(slot, source.take(), cx);
            }
        } else if (may_pickup(slot, cx) && may_place(slot, source)) {
            const u32 max = max_for(slot, source);
            ItemStack was = target;
            moved_whole(target);
            if (source.count() > max) {
                set_by_player(slot, source.split(max), cx);
                taken_out(slot, cx, was);
                if (!inv.add(-1, was, cx.creative)) cx.fx.push_back(Effect::drop(std::move(was), true, true));
            } else {
                moved_whole(source);
                set_by_player(slot, source.take(), cx);
                source = std::move(was);
                taken_out(slot, cx, source, &source);
            }
        }
        return true;
    }

    if (input == C::kClone && cx.creative && carried.empty() && slot >= 0) {
        if (!at(slot).empty()) carried = at(slot).with_count(at(slot).max_stack());  // Slot.safeClone
        // (CartographyTableMenu's result slot: "result.getItem().onCraftedBy(result, player)" of the copy)
        if (kind_ == Kind::kCartography && kind_of(slot) == SlotKind::kStationOut && cx.w) cx.w->crafted(cx.w->game, carried);
        return true;
    }

    if (input == C::kThrow && carried.empty() && slot >= 0) {
        const u32 amount = button == 0 ? 1 : at(slot).count();
        // With ctrl (button 1): again for as long as the slot refills with the same item - which
        // only a crafting result does.
        for (;;) {
            ItemStack out = safe_take(slot, amount, kNoLimit, cx);
            if (out.empty()) break;  // LivingEntity.drop does nothing with an empty stack
            const bool again = button == 1 && same_item(at(slot), out);
            cx.fx.push_back(Effect::drop(std::move(out), true, true));
            if (!again) break;
        }
        return true;
    }

    if (input == C::kPickupAll && slot >= 0) {  // double click: gather the same item onto the cursor
        if (carried.empty() || (!at(slot).empty() && may_pickup(slot, cx))) return true;
        const i32 start = button == 0 ? 0 : size - 1, step = button == 0 ? 1 : -1;
        for (int pass = 0; pass < 2; ++pass) {  // partial stacks first, full ones after
            for (i32 i = start; i >= 0 && i < size && carried.count() < carried.max_stack(); i += step) {
                const ItemStack& target = at(i);
                // canTakeItemForPickAll: not out of a crafting result - nor a stonecutter's, a smithing table's, a
                // cartography table's (a loom's and a grindstone's menus do not say so).
                if (kind_ == Kind::kMerchant) break;  // MerchantMenu.canTakeItemForPickAll: "return false", of every slot
                if (target.empty() || !quick_replace(i, carried) || !may_pickup(i, cx) || kind_of(i) == SlotKind::kResult ||
                    (kind_of(i) == SlotKind::kStationOut && kind_ != Kind::kLoom && kind_ != Kind::kGrindstone))
                    continue;
                if (pass == 0 && target.count() == target.max_stack()) continue;
                const u32 all = target.count(), room = carried.max_stack() - carried.count();
                carried.grow(safe_take(i, all, room, cx).count());
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------------------- stations

// The slotsChanged of the menus that keep nothing, as each has it - asked whenever one of its inputs may have
// changed (their containers' setChanged), which is more often than anything changed: each is a function of what
// the menu holds. Nothing here tells the client: a click's changes go out when the click is done
// (handleContainerClick: suppressRemoteUpdates).
void Menu::station_changed(const Ctx& cx) {
    works(table_, 3);
    switch (kind_) {
        case Kind::kStonecutter:
            // "if (!input.is(this.input.getItem()))" setupRecipeList: another item, and nothing is chosen
            if (table_[0].item() != station_item_) {
                station_item_ = static_cast<u16>(table_[0].item());
                cuts_by_ = listed_by(cx);
                data_ = -1;
                table_result_ = {};
            }
            break;
        case Kind::kLoom: loom_changed(); break;
        case Kind::kGrindstone: table_result_ = item::grind(table_[0], table_[1]); break;  // createResult
        case Kind::kSmithing: {
            // ItemCombinerMenu.slotsChanged: createResult; then SmithingMenu's: three stacks that make nothing
            const u64 before = item::recipe_steps;
            table_result_ = item::smith(table_[0], table_[1], table_[2], &used_[1]);
            looked(before);
            data_ = !table_[0].empty() && !table_[1].empty() && !table_[2].empty() && table_result_.empty();
            break;
        }
        case Kind::kCartography: cartography_changed(cx); break;
        default: break;
    }
}

// StonecutterMenu.setupResultSlot: what the chosen recipe makes of the input, nothing without one.
void Menu::stonecutter_result() {
    used_[1] = item::kNoRecipe, table_result_ = {};
    if (data_ < 0) return;
    const item::Recipes& of = item::tables_of(cuts_by_);
    const u32 index = static_cast<u32>(data_);
    // (One that is there no more is cut by all the same, and learnt by nobody.)
    used_[1] = item::row_now(of, item::RecipeTable::kStonecutting, item::stonecut_recipe(table_[0], index, &of));
    table_result_ = item::stonecut(table_[0], index, &of);
}

// LoomMenu.slotsChanged
void Menu::loom_changed() {
    const ItemStack& banner = table_[0];
    const ItemStack& dye = table_[1];
    if (banner.empty() || dye.empty()) {
        table_result_ = {};
        pattern_count_ = 0;
        data_ = -1;
        return;
    }
    const bool valid = data_ >= 0 && data_ < pattern_count_;
    const u16 chosen = valid ? patterns_[data_] : 0;  // previousSelectablePatterns.get(selectedPattern)
    pattern_count_ = static_cast<u8>(item::loom_patterns(table_[2], patterns_));
    i32 show = -1;  // patternToDisplay
    if (pattern_count_ == 1) {
        data_ = 0;
        show = patterns_[0];
    } else if (!valid) {
        data_ = -1;
    } else {
        const u16* found = std::find(patterns_, patterns_ + pattern_count_, chosen);
        data_ = found == patterns_ + pattern_count_ ? -1 : static_cast<i32>(found - patterns_);
        if (data_ >= 0) show = chosen;
    }
    if (show < 0) {
        table_result_ = {};
    } else if (item::banner_layers(banner) >= 6) {  // hasMaxPatterns
        data_ = -1;
        table_result_ = {};
    } else {
        table_result_ = item::loom_result(banner, dye, static_cast<u32>(show));
    }
}

// CartographyTableMenu.slotsChanged and setupResultSlot. (A result that stands while its map has no data stays:
// vanilla's returns before it looks at it.)
void Menu::cartography_changed(const Ctx& cx) {
    const ItemStack& map = table_[0];
    const ItemStack& additional = table_[1];
    if (!table_result_.empty() && (map.empty() || additional.empty())) {
        table_result_ = {};
        return;
    }
    if (map.empty() || additional.empty()) return;
    u8 scale = 0;
    bool locked = false;
    if (!cx.w || !cx.w->map_facts(cx.w->game, map, scale, locked)) return;
    // MapPostProcessing: LOCK 0, SCALE 1
    const auto marked = [&](u32 how) {
        u8 bytes[16];
        item::PatchBuilder patch(map.patch());
        patch.set(item::component::kMapPostProcessing, {bytes, static_cast<usize>(put_varint(bytes, how) - bytes)});
        item::PatchId id = 0;
        return patch.build(id) == item::Verdict::kOk ? ItemStack(map.item(), 1, id) : ItemStack();
    };
    ItemStack result;
    if (additional.item() == gen::item::kPaper && item::is_extendable_map(map) && !locked && scale < 4)
        result = marked(1);
    else if (additional.item() == gen::item::kGlassPane && !locked)
        result = marked(0);
    else if (additional.item() == gen::item::kMap)
        result = map.with_count(2);
    if (!matches(result, table_result_)) table_result_ = std::move(result);
}

// ---------------------------------------------------------------------------- the enchanting table

void Menu::open_enchantment(i32 seed) {
    for (u32 i = 0; i < 3; ++i)
        enchant_[enchanting::kCost + i] = 0, enchant_[enchanting::kClue + i] = -1, enchant_[enchanting::kClueLevel + i] = -1;
    enchant_[enchanting::kSeed] = seed;
}

// EnchantmentMenu.slotsChanged: of its container, whichever of the two changed. (Its broadcastChanges, in the branch of
// an item that may be enchanted, finds nothing to send that the click or the button would not send anyway: a click
// holds it back, and the button's slotsChanged are of an item enchanted already - Game::enchant_button.)
void Menu::enchant_changed(const Ctx& cx) {
    if (kind_ != Kind::kEnchantment) return;
    enchanting::offers(table_[0], enchant_[enchanting::kSeed], cx.shelves, enchant_);
}

bool Menu::button(i32 id, const Ctx& cx) {
    c_ = cx.c;
    if (kind_ == Kind::kStonecutter) {
        if (data_ == id) return false;
        if (id >= 0 &&
            static_cast<u32>(id) < item::stonecut_count(table_[0], &item::tables_of(cuts_by_))) {  // isValidRecipeIndex
            data_ = id;
            stonecutter_result();
        }
        return true;
    }
    if (kind_ == Kind::kLoom) {
        if (id < 0 || id >= pattern_count_) return false;
        data_ = id;
        works(table_, 3);
        // setupResultSlot: "if (!ItemStack.matches(result, resultSlot.getItem())) resultSlot.set(result)"
        table_result_ = item::loom_result(table_[0], table_[1], patterns_[id]);
        return true;
    }
    return false;  // AbstractContainerMenu.clickMenuButton
}

// ---------------------------------------------------------------------------- other packets

void Menu::set_creative(i32 slot, ItemStack stack, const Ctx& cx) {
    // The player's own menu, whichever is open: its slots, its state id, its cursor.
    const Kind was = kind_;
    kind_ = Kind::kInventory;
    remote_is(slot, stack);
    moved_whole(at(slot));
    set_by_player(slot, std::move(stack), cx);
    kind_ = was;
}

void Menu::open(Kind kind, u32 container_id, u32 rows, u32 slots, bool crafter, bool shulker) {
    crafter_ = crafter;
    shulker_ = shulker;
    shown_ = {};
    for (ItemStack& s : shown_of_) s = {};
    DCHECK(kind_ == Kind::kInventory && kind != Kind::kInventory);
    own_carried_ = std::move(carried);  // each menu has a cursor of its own
    carried = {};
    kind_ = kind;
    container_id_ = static_cast<u8>(container_id);
    rows_ = static_cast<u8>(rows);
    slots_ = static_cast<u8>(slots ? slots : rows * 9);
    anvil_[0] = anvil_[1] = anvil_result_ = {};
    anvil_cost_ = 0, anvil_repair_count_ = 0;
    anvil_only_renaming_ = anvil_named_ = false;
    anvil_name_.clear();
    open_ = Sync{};
    if (kind != Kind::kLectern) std::fill_n(seen_, inv::kItems, ItemStack());
    data_ = 0;
    trade_hint_ = 0, trade_active_ = -1;
    station_item_ = 0, cuts_by_ = {};
    pattern_count_ = 0;
    used_[1] = item::kNoRecipe;
}

void Menu::close(const Ctx& cx) {
    c_ = cx.c;
    // AbstractContainerMenu.removed: dropOrPlaceInInventory for the cursor.
    if (!carried.empty()) inv.place_back(carried.take(), cx.creative, cx.fx);
    if (kind_ == Kind::kInventory) {  // InventoryMenu.removed: the crafting grid too
        result_ = {};
        for (ItemStack& cell : craft) inv.place_back(cell.take(), cx.creative, cx.fx);
        return;
    }
    // CraftingMenu.removed: clearContainer(craftSlots) - and a station's "clearContainer(player, <its inputs>)"
    if (kind_ == Kind::kCrafting || station(kind_)) {
        for (ItemStack& cell : table_) inv.place_back(cell.take(), cx.creative, cx.fx);
        table_result_ = {};
        cuts_by_ = {};
    }
    if (kind_ == Kind::kAnvil) {  // ItemCombinerMenu.removed: clearContainer(inputSlots) - the result is nobody's
        for (ItemStack& in : anvil_) inv.place_back(in.take(), cx.creative, cx.fx);
        anvil_result_ = {};
    }
    // EnchantmentMenu.removed: clearContainer(enchantSlots) - the item and the lapis back into the inventory. MerchantMenu.
    // removed: "placeItemBackInInventory(tradeContainer.removeItemNoUpdate(i))" of the two - and what would be bought is
    // nobody's.
    if (kind_ == Kind::kEnchantment || kind_ == Kind::kMerchant) {
        for (u32 k = 0; k < 2; ++k) inv.place_back(table_[k].take(), cx.creative, cx.fx);
        table_result_ = {};
    }
    // BeaconMenu.removed: "player.drop(paymentSlot.remove(...), false)" - the payment is thrown out, not put back.
    if (kind_ == Kind::kBeacon && !table_[0].empty()) cx.fx.push_back(Effect::drop(table_[0].take(), false, false));
    // inventoryMenu.transferState(containerMenu): both menus show the inventory's 36 slots, and
    // what the client holds there is what the closing menu knew.
    // (A lectern's menu shows none of them: what the client holds of the inventory is what it held.)
    const i32 base = inventory_base();
    for (i32 k = 0; k < kInventorySlots && kind_ != Kind::kLectern; ++k) {
        const i32 from = base + k, to = menu_slot::kInvFirst + k;
        // (A menu that closes with all of it still owed: what its client holds of them is not known.)
        const bool known = !open_.owed && ((open_.known[from >> 6] >> (from & 63)) & 1);
        own_.remote[to] = known ? open_.remote[from] : ItemStack();
        own_.known[0] = (own_.known[0] & ~(1ull << to)) | (static_cast<u64>(known) << to);
    }
    kind_ = Kind::kInventory;
    carried = std::move(own_carried_);
    own_carried_ = {};
    open_ = Sync{};
}

void Menu::own_removed(const Ctx& cx) {
    ItemStack& cursor = kind_ == Kind::kInventory ? carried : own_carried_;
    if (!cursor.empty()) inv.place_back(cursor.take(), cx.creative, cx.fx);
    result_ = {};
    for (ItemStack& cell : craft) inv.place_back(cell.take(), cx.creative, cx.fx);
}

void Menu::forget() {
    for (ItemStack& s : inv.items) s = {};
    inv.selected = 0;
    for (ItemStack& cell : craft) cell = {};
    carried = {}, own_carried_ = {}, result_ = {};
    used_[0] = item::kNoRecipe;
}

void Menu::leave(Effects& fx) {
    const auto drop = [&fx](ItemStack& s) {
        if (!s.empty()) fx.push_back(Effect::drop(s.take(), false, false));
    };
    drop(kind_ == Kind::kInventory ? carried : own_carried_);  // inventoryMenu.removed: its cursor, its grid
    result_ = {};
    for (ItemStack& cell : craft) drop(cell);
    if (kind_ == Kind::kInventory) return;
    drop(carried);  // containerMenu.removed
    if (kind_ == Kind::kCrafting || station(kind_)) {
        for (ItemStack& cell : table_) drop(cell);
        table_result_ = {};
    }
    if (kind_ == Kind::kAnvil) {
        for (ItemStack& in : anvil_) drop(in);
        anvil_result_ = {};
    }
    if (kind_ == Kind::kBeacon) drop(table_[0]);
    if (kind_ == Kind::kEnchantment || kind_ == Kind::kMerchant) drop(table_[0]), drop(table_[1]), table_result_ = {};
    kind_ = Kind::kInventory;
    open_ = Sync{};
}

ItemStack Menu::take_from_hand(bool all) {
    ItemStack& hand = inv.selected_item();
    ItemStack out = hand.split(all ? hand.count() : 1);
    // containerMenu.findSlot(inventory, selected): the client took it out of its own copy before it asked.
    remote_is(kind_ == Kind::kInventory ? slot_of(inv.selected) : inventory_base() + 27 + inv.selected, hand);
    return out;
}

void Menu::swap_hands(const Ctx& cx) {
    // setItemInHand twice: LivingEntity.setItemSlot runs the equip hook for each hand it fills.
    ItemStack off = std::move(inv.items[inv::kOffhand]);
    ItemStack main = std::move(inv.selected_item());
    ++inv.hand_moved;
    equip_hook(equip::kOffhand, off, main, cx);
    equip_hook(equip::kMainhand, main, off, cx);
    inv.items[inv::kOffhand] = std::move(main);
    inv.selected_item() = std::move(off);
}

void Menu::pick(const ItemStack& stack, bool creative) {
    if (const i32 slot = inv.find_matching(stack); slot != -1) {
        if (slot < static_cast<i32>(inv::kHotbarSize))
            inv.selected = static_cast<u8>(slot);
        else
            inv.pick_slot(slot);
    } else if (creative) {
        inv.add_and_pick(stack);
    }
}

// ---------------------------------------------------------------------------- synchronisation

void Menu::remote_is(i32 slot, const ItemStack& stack) {
    sync().remote[slot] = stack;
    sync().known[slot >> 6] |= 1ull << (slot & 63);
}
void Menu::remote_is_unknown(i32 slot) {
    sync().remote[slot] = {};
    sync().known[slot >> 6] &= ~(1ull << (slot & 63));
}
void Menu::remote_carried_is(const ItemStack& stack) {
    sync().remote_carried = stack;
    sync().carried_known = true;
}
void Menu::remote_carried_is_unknown() {
    sync().remote_carried = {};
    sync().carried_known = false;
}
void Menu::own_remote_is_unknown(i32 slot) {
    own_.remote[slot] = {};
    own_.known[0] &= ~(1ull << slot);
}

// CrafterMenu.refreshRecipeResult (at its making, and whenever a change of a slot is found): what the nine make.
// CrafterBlockEntity.containerData: 0..8 a slot that is shut, 9 a signal holds it.
static i32 crafter_data(const Chest& crafter, u32 i) { return i < 9 ? (crafter.disabled >> i & 1) : crafter.triggered ? 1 : 0; }

static u32 bytes_in(const ItemStack* in, u32 n) {
    u32 bytes = 0;
    for (u32 k = 0; k < n; ++k) bytes += item::patch_bytes(in[k]);
    return bytes;
}
u32 Menu::at_bundle(i32 slot) const {
    if (slot < 0 || slot >= slot_count() || !(is_bundle(carried) || is_bundle(at(slot)))) return 0;
    return item::patch_bytes(carried) + item::patch_bytes(at(slot));
}
u32 Menu::own_at_work(i32 slot) const {
    const u32 grid = bytes_in(craft, 4);
    // (A click elsewhere puts nothing into the grid - but one outside of the window may end a drag that went over it.)
    const bool there = slot == menu_slot::kOutside || (slot >= menu_slot::kCraftFirst && slot < menu_slot::kCraftEnd);
    return grid == 0 && !there ? 0 : grid + item::patch_bytes(kind_ == Kind::kInventory ? carried : own_carried_);
}
u32 Menu::at_work(i32 slot, const Containers& c) {
    c_ = c;
    // A click with a bundle, or on one, has all of it read and written anew.
    if (const u32 bundle = at_bundle(slot)) return bundle;
    if (kind_ == Kind::kInventory) return own_at_work(slot);
    if (kind_ == Kind::kAnvil) return bytes_in(anvil_, 2) + item::patch_bytes(carried);
    if (kind_ == Kind::kCrafting || station(kind_)) return bytes_in(table_, 9) + item::patch_bytes(carried);
    if (crafter() && c.chest[0]) return bytes_in(c.chest[0], 9) + item::patch_bytes(carried);
    // (A merchant's result is a stack that is there already; what costs is asking all it sells, which a tag may say any number
    // of.)
    if (kind_ == Kind::kMerchant && c.offers) return static_cast<u32>(c.offers->size()) * kOfferAsked;
    return 0;  // (the rest hold what they are given)
}

void Menu::show_made(const Containers& c) {
    bool same = true;
    for (u32 k = 0; k < 9; ++k) same &= matches(shown_of_[k], c.chest[0][k]);
    if (LIKELY(same)) return;  // (its nine are looked at every tick, while its screen is open)
    std::copy_n(c.chest[0], 9, shown_of_);
    works(shown_of_, 9);
    const u64 before = item::recipe_steps;
    shown_ = item::craft(shown_of_, 3, 3, c.world);
    looked(before);
}

void Menu::send_all(base::ByteBuf& out, i32 threshold, const Containers& c) {
    c_ = c;
    sync().owed = false;
    if (crafter()) show_made(c);
    const i32 n = slot_count();
    ItemView items[menu_slot::kMax];
    for (i32 slot = 0; slot < n; ++slot) {
        items[slot] = item::view(at(slot));
        remote_is(slot, at(slot));
    }
    remote_carried_is(carried);
    const cb::ContainerSetContent all{container_id(), next_state_id(), {items, static_cast<usize>(n)}, item::view(carried)};
    const usize bound = all.bound();
    told_ += bound;
    if (LIKELY(bound + 16 <= proto::kMaxFrame)) {
        write_packet(out, threshold, all);
    } else {
        // Heavy stacks, more of them than one frame holds: the same slots one by one, under the
        // same state id - which leaves a client with what the one packet would have.
        for (i32 slot = 0; slot < n; ++slot)
            write_packet(out, threshold,
                         cb::ContainerSetSlot{all.container_id, all.state_id, static_cast<i16>(slot), items[slot]});
        write_packet(out, threshold, cb::SetCursorItem{all.carried});
    }
    if (crafter()) {
        for (u32 i = 0; i < kCrafterData; ++i) {
            open_.remote_data[i] = crafter_data(*c.crafter, i);
            write_packet(out, threshold,
                         cb::ContainerSetData{container_id(), static_cast<i16>(i), static_cast<i16>(open_.remote_data[i])});
        }
    }
    if (kind_ == Kind::kAnvil) {  // (its one DataSlot: the cost)
        open_.remote_data[0] = anvil_cost_;
        write_packet(out, threshold, cb::ContainerSetData{container_id(), 0, static_cast<i16>(anvil_cost_)});
    }
    if (has_data()) {
        open_.remote_data[0] = data_;
        write_packet(out, threshold, cb::ContainerSetData{container_id(), 0, static_cast<i16>(data_)});
    }
    if (kind_ == Kind::kEnchantment) {  // (EnchantmentMenu's ten, in the order it adds them)
        for (u32 i = 0; i < std::size(enchant_); ++i) {
            open_.remote_data[i] = enchant_[i];
            write_packet(out, threshold,
                         cb::ContainerSetData{container_id(), static_cast<i16>(i), static_cast<i16>(enchant_[i])});
        }
    }
    // (BrewingStandMenu's four numbers, LecternMenu's page. None: as in send_changes, which may have come here for a menu
    // that was owed.)
    for (u32 i = 0; c.numbers && i < numbers_shown(); ++i) {
        open_.remote_data[i] = c.numbers[i];
        write_packet(out, threshold,
                     cb::ContainerSetData{container_id(), static_cast<i16>(i), static_cast<i16>(open_.remote_data[i])});
    }
    if (kind_ != Kind::kFurnace) return;
    for (u32 i = 0; i < Furnace::kDataCount; ++i) {  // sendInitialData: every data slot after the content
        open_.remote_data[i] = c.furnace->data(i);
        write_packet(out, threshold,
                     cb::ContainerSetData{container_id(), static_cast<i16>(i), static_cast<i16>(open_.remote_data[i])});
    }
}

void Menu::send_changes(base::ByteBuf& out, i32 threshold, const Containers& c) {
    c_ = c;
    Sync& s = sync();
    if (UNLIKELY(s.owed)) return send_all(out, threshold, c);
    if (crafter()) show_made(c);
    const i32 n = slot_count();
    for (i32 slot = 0; slot < n; ++slot) {
        const ItemStack& now = at(slot);
        if (LIKELY((s.known[slot >> 6] >> (slot & 63)) & 1) && LIKELY(matches(s.remote[slot], now))) continue;
        remote_is(slot, now);
        tell(now);
        write_packet(out, threshold,
                     cb::ContainerSetSlot{container_id(), next_state_id(), static_cast<i16>(slot), item::view(now)});
    }
    if (!(s.carried_known && matches(s.remote_carried, carried))) {
        remote_carried_is(carried);
        tell(carried);
        write_packet(out, threshold, cb::SetCursorItem{item::view(carried)});
    }
    if (crafter()) {
        for (u32 i = 0; i < kCrafterData; ++i) {
            const i32 now = crafter_data(*c.crafter, i);
            if (now == s.remote_data[i]) continue;
            s.remote_data[i] = now;
            write_packet(out, threshold, cb::ContainerSetData{container_id(), static_cast<i16>(i), static_cast<i16>(now)});
        }
    }
    // (No numbers: what showed them is gone, and the menu is about to close.)
    for (u32 i = 0; c.numbers && i < numbers_shown(); ++i) {
        const i32 now = c.numbers[i];
        if (now == s.remote_data[i]) continue;
        s.remote_data[i] = now;
        write_packet(out, threshold, cb::ContainerSetData{container_id(), static_cast<i16>(i), static_cast<i16>(now)});
    }
    if (kind_ == Kind::kAnvil && anvil_cost_ != s.remote_data[0]) {
        s.remote_data[0] = anvil_cost_;
        write_packet(out, threshold, cb::ContainerSetData{container_id(), 0, static_cast<i16>(anvil_cost_)});
    }
    if (has_data() && data_ != s.remote_data[0]) {
        s.remote_data[0] = data_;
        write_packet(out, threshold, cb::ContainerSetData{container_id(), 0, static_cast<i16>(data_)});
    }
    if (kind_ == Kind::kEnchantment) {
        for (u32 i = 0; i < std::size(enchant_); ++i) {
            if (enchant_[i] == s.remote_data[i]) continue;
            s.remote_data[i] = enchant_[i];
            write_packet(out, threshold,
                         cb::ContainerSetData{container_id(), static_cast<i16>(i), static_cast<i16>(enchant_[i])});
        }
    }
    if (kind_ != Kind::kFurnace) return;
    for (u32 i = 0; i < Furnace::kDataCount; ++i) {  // synchronizeDataSlotToRemote
        const i32 now = c.furnace->data(i);
        if (now == s.remote_data[i]) continue;
        s.remote_data[i] = now;
        write_packet(out, threshold, cb::ContainerSetData{container_id(), static_cast<i16>(i), static_cast<i16>(now)});
    }
}

void Menu::send_own_changes(base::ByteBuf& out, i32 threshold) {
    const Kind was = kind_;
    if (was != Kind::kInventory) std::swap(carried, own_carried_);
    kind_ = Kind::kInventory;
    send_changes(out, threshold);
    kind_ = was;
    if (was != Kind::kInventory) std::swap(carried, own_carried_);
}

}  // namespace server
