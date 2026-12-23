// SPDX-License-Identifier: GPL-3.0-or-later
// A recipe laid into the grid of the menu that is open (place_recipe.hpp says what is vanilla's here):
//   AbstractCraftingMenu.handlePlacement (InventoryMenu, CraftingMenu), AbstractFurnaceMenu.handlePlacement
//   ServerPlaceRecipe (placeRecipe, tryPlaceRecipe, clearGrid, calculateAmountToCraft, moveItemToGrid, testClearGrid)
//   StackedContents.RecipePicker (tryPick, tryPickAll, findNewItemAssignmentPath), StackedItemContents
//   Inventory.findSlotMatchingCraftingIngredient, fillStackedContents
#include "server/records/place_recipe.hpp"

#include <bit>

#include "server/items/inventory.hpp"

namespace server {

using item::ItemStack;
using item::Placement;

// ---------------------------------------------------------------------------- what there is, and for what

bool StackedItems::usable(const ItemStack& s) {
    if (LIKELY(!s.has_patch())) return true;
    return !s.damaged() && !s.enchanted() &&
           item::patches().find(s.patch(), item::component::kCustomName).state != item::Patches::State::kSet;
}

void StackedItems::account(u32 item, u32 count) {
    for (u32 k = 0; k < count_; ++k) {
        if (item_[k] != item) continue;
        amount_[k] += static_cast<i32>(count);
        return;
    }
    DCHECK(count_ < kMost);
    if (count_ == kMost) return;
    item_[count_] = static_cast<u16>(item);
    amount_[count_++] = static_cast<i32>(count);
}

// getUniqueAvailableIngredientItems and setInitialConnections.
void StackedItems::connect(const Placement& needs) {
    items_ = 0, ingredients_ = needs.count;
    for (u32 k = 0; k < count_; ++k) {
        steps += needs.count;
        if (amount_[k] <= 0) continue;
        u32 takes = 0;
        for (u32 i = 0; i < needs.count; ++i) takes |= static_cast<u32>(item::accepts(needs.ingredients[i], item_[k])) << i;
        if (!takes) continue;
        pick_[items_] = static_cast<u8>(k);
        takes_[items_++] = static_cast<u16>(takes);
    }
}

// tryAssigningNewItem and findNewItemAssignmentPath: from an item of which there is enough still, by way of an ingredient that
// takes it, the item that has that ingredient already, another ingredient that takes that one ... to an ingredient that has none.
// Items and ingredients are looked at in their order, and none twice in one search.
i32 StackedItems::assign_path(i32 capacity) {
    u32 seen_ingredients = 0;
    u64 seen_items = 0;
    for (u32 start = 0; start < items_; ++start) {
        ++steps;
        if (amount_[pick_[start]] < capacity) continue;
        u32 length = 0;
        seen_items |= 1ull << start;
        path_[length++] = static_cast<u8>(start);
        while (length != 0) {
            ++steps;
            const u32 last = path_[length - 1];
            if (length % 2 != 0) {  // an item: isPathIndexItem(pathLength - 1)
                const u32 open = takes_[last] & ~seen_ingredients & ~static_cast<u32>(assigned_[last]);
                if (open) {
                    const u32 ingredient = static_cast<u32>(std::countr_zero(open));
                    seen_ingredients |= 1u << ingredient;
                    path_[length++] = static_cast<u8>(ingredient);
                    continue;
                }
            } else {
                if (!(satisfied_ >> last & 1)) return static_cast<i32>(length);
                const i32 has = given_[last];
                if (has >= 0 && !(seen_items >> has & 1)) {
                    seen_items |= 1ull << has;
                    path_[length++] = static_cast<u8>(has);
                    continue;
                }
            }
            --length;
        }
    }
    return 0;
}

bool StackedItems::try_pick(i32 capacity, u16* used) {
    if (capacity <= 0) return true;
    for (u32 k = 0; k < items_; ++k) assigned_[k] = 0;
    given_.fill(-1);
    satisfied_ = 0;
    while (const i32 length = assign_path(capacity)) {
        amount_[pick_[path_[0]]] -= capacity;  // take
        satisfied_ |= static_cast<u16>(1u << path_[static_cast<u32>(length) - 1]);
        // Along the path each item is given the ingredient behind it, and gives up the one before it.
        for (u32 i = 0; i + 1 < static_cast<u32>(length); ++i) {
            if (i % 2 == 0) {
                assigned_[path_[i]] |= static_cast<u16>(1u << path_[i + 1]);
                given_[path_[i + 1]] = static_cast<i8>(path_[i]);
            } else {
                assigned_[path_[i + 1]] &= static_cast<u16>(~(1u << path_[i]));
            }
        }
    }
    const bool all = satisfied_ == (1u << ingredients_) - 1;
    for (u32 i = 0; i < ingredients_; ++i) {
        if (given_[i] < 0) continue;
        const u32 k = pick_[static_cast<u32>(given_[i])];
        amount_[k] += capacity;  // put
        if (all && used) used[i] = item_[k];
    }
    return all;
}

bool StackedItems::can_craft(const Placement& needs, i32 amount, u16* used) {
    if (needs.slot_count == 0) return false;
    connect(needs);
    return try_pick(amount, used);
}

// tryPickAll, and getResultUpperBound.
i32 StackedItems::biggest(const Placement& needs) {
    connect(needs);
    i32 bound = std::numeric_limits<i32>::max();
    for (u32 i = 0; i < needs.count; ++i) {
        i32 most = 0;
        for (u32 k = 0; k < items_ && most < bound; ++k)
            if (takes_[k] >> i & 1) most = std::max(most, amount_[pick_[k]]);
        bound = std::min(bound, most);
        if (bound == 0) break;
    }
    // "min(maxSize, getResultUpperBound(ingredients)) + 1"
    i32 least = 0, above = std::min(bound, std::numeric_limits<i32>::max() - 1) + 1;
    for (;;) {
        const i32 mid = least + (above - least) / 2;
        if (!try_pick(mid, nullptr)) {
            above = mid;
            continue;
        }
        if (above - least <= 1) return mid;
        least = mid;
    }
}

// ---------------------------------------------------------------------------- the grid

// testClearGrid: is there room in the inventory for what lies in the grid? (Asked of who cannot throw things out for nothing. Two
// stacks of one item are taken to fit into one free slot, whatever their components: "ItemStack.isSameItem".)
bool Menu::grid_can_be_cleared(i32 first, i32 n) const {
    ItemStack held[9];
    u32 holds = 0, free = 0;
    for (u32 i = 0; i < inv::kItems; ++i) free += inv.items[i].empty();
    for (i32 k = 0; k < n; ++k) {
        ItemStack stack = at(first + k);
        if (stack.empty() || inv.slot_with_remaining_space(stack) != -1) continue;
        if (holds > free) return false;
        for (u32 h = 0; h < holds; ++h) {
            ItemStack& other = held[h];
            const u32 most = other.max_stack();
            if (!same_item(other, stack) || other.count() == most || other.count() + stack.count() > most) continue;
            other.grow(stack.count());
            stack.set_count(0);
            break;
        }
        if (stack.empty()) continue;
        if (holds >= free) return false;
        held[holds++] = std::move(stack);
    }
    return true;
}

// clearGrid: what lies in the slots back into the inventory, or out into the world - of a furnace what it has cooked, too - and
// clearCraftingContent. What the player's own grid makes in between its client is told (its slotsChanged runs for every cell).
void Menu::clear_grid(i32 first, i32 n, const Ctx& cx) {
    const bool furnace = kind_ == Kind::kFurnace;
    const auto put_back = [&](i32 slot) {
        ItemStack copy = at(slot);
        inv.put_back(copy, cx.creative, cx.fx);
        set(slot, std::move(copy), cx);
    };
    for (i32 k = 0; k < n; ++k) put_back(first + k);
    if (furnace) {
        put_back(static_cast<i32>(Furnace::kResult));
        set(static_cast<i32>(Furnace::kInput), {}, cx);
        set(static_cast<i32>(Furnace::kResult), {}, cx);
        return;
    }
    at(0) = {};  // "resultSlots.clearContent(); craftSlots.clearContent()"
    for (i32 k = 0; k < n; ++k) at(first + k) = {};
}

// moveItemToGrid: from the first stack of it in the inventory that is usable and - where the cell holds some already - the same.
// How many are still to come; -1: there is none.
i32 Menu::move_to_grid(i32 slot, u32 item, i32 count, const Ctx& cx) {
    ItemStack& target = at(slot);
    for (u32 i = 0; i < inv::kItems; ++i) {
        ItemStack& in = inv.items[i];
        if (in.empty() || in.item() != item || !StackedItems::usable(in)) continue;
        if (!target.empty() && !same_item_same_components(target, in)) continue;
        ItemStack taken;
        if (count < static_cast<i32>(in.count())) {
            taken = in.split(static_cast<u32>(count));
        } else {
            moved_whole(in);
            taken = in.take();
        }
        const u32 n = taken.count();
        if (target.empty())
            set(slot, std::move(taken), cx);
        else
            target.grow(n);  // (the menu does not hear of that: "itemInTargetSlot.grow(takenCount)")
        return count - static_cast<i32>(n);
    }
    return -1;
}

// ServerPlaceRecipe.placeRecipe(recipe, availableItems). `there`: what lies in the grid makes the recipe already.
void Menu::lay_recipe(StackedItems& have, const Placement& needs, bool there, bool all, i32 first, u32 side, const Ctx& cx) {
    const i32 n = static_cast<i32>(side * side);
    const i32 biggest = have.biggest(needs);
    i32 smallest = std::numeric_limits<i32>::max();
    for (i32 k = 0; there && k < n; ++k) {
        const ItemStack& s = at(first + k);
        if (s.empty()) continue;
        const i32 count = static_cast<i32>(s.count());
        if (std::min(biggest, static_cast<i32>(s.max_stack())) < count + 1) return;  // as much as there can be
        smallest = std::min(smallest, count);
    }
    // calculateAmountToCraft, and clampToMaxStackSize: by what a stack of each item may be as it is made
    i32 amount = all ? biggest : !there ? 1 : smallest == std::numeric_limits<i32>::max() ? smallest : smallest + 1;
    u16 used[9];
    if (!have.can_craft(needs, amount, used)) return;
    const i32 asked = amount;
    for (u32 k = 0; k < needs.count; ++k) amount = std::min(amount, static_cast<i32>(world::item_info(used[k]).max_stack));
    if (amount != asked && !have.can_craft(needs, amount, used)) return;
    clear_grid(first, n, cx);
    // PlaceRecipeHelper: a ShapedRecipe by its pattern's size, any other from cell to cell
    lay_out(side, side, needs.width ? needs.width : side, needs.height ? needs.height : side, needs.slot_count,
            [&](u32 entry, u32 cell) {
                const i32 ingredient = needs.slots[entry];
                if (ingredient == Placement::kEmptySlot) return;
                for (i32 left = amount; left > 0;) {
                    left = move_to_grid(first + static_cast<i32>(cell), used[ingredient], left, cx);
                    if (left == -1) return;
                }
            });
}

bool Menu::place_recipe(item::RecipeTable table, u32 row, bool all, const Ctx& cx) {
    c_ = cx.c;
    // (A recipe of another kind than the menu's - which no client's book shows there - runs vanilla into a ClassCastException,
    // for it is asked whether it matches what it cannot read. A furnace asks no more than that a recipe is made of one stack.)
    const bool furnace = kind_ == Kind::kFurnace;
    const bool fits = furnace ? table == item::RecipeTable::kCooking || table == item::RecipeTable::kStonecutting
                              : has_book() && table == item::RecipeTable::kCrafting;
    if (!fits) return false;
    const Placement needs = item::placement_of(table, row);
    if (needs.slot_count == 0) return false;  // isImpossibleToPlace
    const u32 side = furnace ? 1 : kind_ == Kind::kCrafting ? 3 : 2;
    const i32 first = furnace ? static_cast<i32>(Furnace::kInput) : 1, n = static_cast<i32>(side * side);
    StackedItems have;
    bool ghost = false;
    placing_ = kind_ == Kind::kCrafting;  // beginPlacingRecipe (InventoryMenu's does nothing: it goes on telling its result)
    if (cx.creative || grid_can_be_cleared(first, n)) {
        for (u32 i = 0; i < inv::kItems; ++i) have.account_simple(inv.items[i]);  // Inventory.fillStackedContents
        // fillCraftSlotsStackedContents: the grid's; of a furnace all three it holds, whatever they are
        for (i32 k = 0; k < (furnace ? static_cast<i32>(Furnace::kSlots) : n); ++k)
            furnace ? have.account(at(k)) : have.account_simple(at(first + k));
        if (have.can_craft(needs, 1)) {
            const bool there = furnace ? !at(first).empty() && item::accepts(needs.ingredients[0], at(first).item())
                                       : item::crafts(row, &at(first), side, side, cx.w);
            lay_recipe(have, needs, there, all, first, side, cx);
        } else {
            clear_grid(first, n, cx);
            ghost = true;
        }
    }
    worked_ += (kPlacing + have.steps * kPlacingStep) * 8;  // (of which an eighth is paid: Game::kMadeShare)
    if (placing_) {                                         // finishPlacingRecipe: "slotChangedCraftingGrid(..., recipe)"
        placing_ = false;
        grid_changed(cx, row);
    }
    return ghost;
}

}  // namespace server
