// SPDX-License-Identifier: GPL-3.0-or-later
// A player's inventory and the menus over it: what is in which slot, what a click does, and
// what the client has been told.
//
// A port of vanilla's (26.3) Inventory, AbstractContainerMenu, and the menus the server opens -
// InventoryMenu (the player's own), ChestMenu, FurnaceMenu, CraftingMenu, AnvilMenu (an ItemCombinerMenu:
// server/blocks/anvil.cpp), and the menus of the other blocks that keep nothing (StonecutterMenu, LoomMenu,
// GrindstoneMenu, SmithingMenu, CartographyTableMenu: "stations" here) - with their slot classes (ResultSlot,
// FurnaceFuelSlot, FurnaceResultSlot, ArmorSlot) and the
// ContainerSynchronizer of ServerPlayer folded in. Plain data and functions over it - no game
// state, no packets beyond its own synchronisation - so that all of it runs in a unit test.
// What a click does *outside* the menu (an item thrown into the world, the sound of armour
// going on, a crafting result shown at once) is returned as a list of Effects for the caller to
// act on, in order.
//
// A player has two menus at any time, as in vanilla: its own (container id 0, always there) and
// the one that is open - which is its own unless a chest, a furnace or a crafting table was
// clicked. One Menu object holds both: the inventory they share, each one's cursor and
// crafting grid, and what the client is known to hold of each.
//
// Numberings, all vanilla's:
//   inventory index   Inventory's own: 0..8 hotbar, 9..35 the rest, 36..39 feet/legs/chest/head,
//                     40 off hand, 41 body, 42 saddle (of a stack that says it is worn there). Used by
//                     set_player_inventory and by "swap with hotbar key N" clicks.
//   menu slot         by menu, used by every container packet:
//     own (46)        0 crafting result, 1..4 crafting grid, 5..8 head/chest/legs/feet,
//                     9..35 inventory, 36..44 hotbar, 45 off hand
//     chest (63, 90)  0..26 (0..53 for a double one) the chest, then inventory, then hotbar
//     furnace (39)    0 input, 1 fuel, 2 result, 3..29 inventory, 30..38 hotbar
//     crafting (46)   0 result, 1..9 the grid, 10..36 inventory, 37..45 hotbar
//     anvil (39)      0 what is worked on, 1 what is added, 2 result, 3..29 inventory, 30..38 hotbar
//     stonecutter (38)  0 input, 1 result, then inventory and hotbar
//     loom (40)         0 banner, 1 dye, 2 pattern, 3 result, ...
//     grindstone (39)   0, 1 the two to grind, 2 result, ...
//     smithing (40)     0 template, 1 base, 2 addition, 3 result, ...
//     cartography (39)  0 map, 1 paper / empty map / glass pane, 2 result, ...
//     brewing (41)    0..2 the bottles, 3 the reagent, 4 the fuel, 5..31 inventory, 32..40 hotbar
//     lectern (1)     0 the book
//     merchant (39)   0, 1 what is paid with, 2 what is bought, 3..29 inventory, 30..38 hotbar
//     mount (38 ..)   0 the saddle, 1 the body's armour, then its chest row by row: three times its columns, of which a
//                     horse has none, a mule five; then inventory and hotbar
//
// What a click with a bundle does, or on one, is server/items/bundles.cpp's (Menu::bundle_click); a recipe that is laid into a
// grid, server/records/place_recipe.cpp's (Menu::place_recipe).
#pragma once

#include <algorithm>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/buf.hpp"
#include "item/equippable.hpp"
#include "item/recipes.hpp"
#include "item/stack.hpp"
#include "item/stations.hpp"
#include "item/trading.hpp"
#include "server/blocks/block_entity.hpp"
#include "server/records/recipe_book.hpp"

namespace server {

class StackedItems;  // server/records/place_recipe.hpp

namespace inv {  // inventory indices
inline constexpr u32 kHotbarSize = 9, kItems = 36;
inline constexpr u32 kFeet = 36, kLegs = 37, kChest = 38, kHead = 39, kOffhand = 40, kBody = 41, kSaddle = 42;
inline constexpr u32 kSize = 43;
}  // namespace inv

namespace menu_slot {  // of the player's own menu
inline constexpr i32 kResult = 0, kCraftFirst = 1, kCraftEnd = 5, kArmorFirst = 5, kArmorEnd = 9;
inline constexpr i32 kInvFirst = 9, kInvEnd = 36, kHotbarFirst = 36, kHotbarEnd = 45, kOffhand = 45, kCount = 46;
inline constexpr i32 kOutside = -999;  // AbstractContainerMenu.SLOT_CLICKED_OUTSIDE
inline constexpr i32 kMax = 90;        // the largest menu: a double chest, 54 + 36
}  // namespace menu_slot

// Something a menu operation asks of the world.
struct Effect {
    enum Kind : u8 {
        kDrop,           // LivingEntity.drop(stack, thrown, prediction)
        kEquipSound,     // LivingEntity.onEquipItem: armour or a shield went on
        kInventorySlot,  // Inventory.createInventoryUpdatePacket: tell the client this slot (set_player_inventory)
        kSetSlot,        // CraftingMenu.slotChangedCraftingGrid: the result slot, sent the moment the grid changes
        // FurnaceResultSlot.checkTakeAchievements: something was taken out of the furnace that is open - the
        // experience its recipes have earned lies at the taker's feet (awardUsedRecipesAndPopExperience)
        kFurnaceTaken,
        // AnvilMenu.onTake: the result was taken off the anvil that is open - the levels it cost go, and the
        // anvil is heard, or is the worse for it (ContainerLevelAccess.execute)
        kAnvilTaken,
        // A station's result was taken (StonecutterMenu / LoomMenu / CartographyTableMenu's result slot, onTake):
        // "level.playSound(null, pos, <its sound>, BLOCKS, 1, 1)" at its block - once a tick for one menu.
        kTakeSound,
        kLevelEvent,  // SmithingMenu.onTake: "level.levelEvent(1044, pos, 0)" at its block
        // GrindstoneMenu's result slot, onTake: experience for what was ground off (`value`: what the enchantments
        // cost - half of it and up to as much again lies at the block), and level event 1042
        kGrindstoneTaken,
        kEquipped,  // LivingEntity.onEquipItem of armor: the game event EQUIP (`value`: 1) or UNEQUIP (0)
        // BundleItem.playInsertSound, playInsertFailSound, playRemoveOneSound: `value` is which (Game::bundle_sound)
        kBundleSound,
        // HorseInventoryMenu's two ArmorSlots: what the mount wears in the equipment slot `slot` is another stack; `value`: a
        // Gear (Game::mount_gear_changed)
        kMountGear,
        // MerchantContainer.updateSellItem: "merchant.notifyTradeUpdated(getItem(2))" - `value`: 1 of something, 0 of nothing
        // (Game::merchant_heard)
        kTradeUpdated,
        // MerchantResultSlot.onTake: "merchant.notifyTrade(offer)" - `value`: which offer (Game::merchant_traded)
        kTraded,
        // ItemStack.onCraftedBy(player, count): the statistic ITEM_CRAFTED of the item `value` - air, too, of a stack that has
        // moved away whole -, by `slot` more: by nothing, where vanilla counts nothing (and says it all the same)
        kCrafted,
        // ResultContainer.awardUsedRecipes, behind the statistic of what was taken: the recipe `value` (a RecipeNumber) made it,
        // of what lay in the grid then - the `slot` stacks behind this one, a kRecipeItem each (Game::recipe_used)
        kRecipeUsed,
        kRecipeItem,
        // BrewingStandMenu$PotionSlot.onTake: "CriteriaTriggers.BREWED_POTION.trigger(player, potionContents)" - `value`: its
        // potion's id and one, 0: it names none
        kPotionTaken,
    };
    // How: only so; one was put on; the last of it was taken by a click ("setByPlayer(EMPTY, taken)")
    enum Gear : u8 { kGearOther, kGearOn, kGearOff };
    Kind kind;
    bool thrown = false;     // kDrop: thrown from the hand (the item remembers who threw it)
    bool predicted = false;  // kDrop: the client has already swung its arm (Prediction.PREDICTED)
    u8 slot = 0;             // kInventorySlot: inventory index. kSetSlot: container id. kMountGear: equipment slot
    // kEquipSound, kTakeSound, kBundleSound: sound_event id. kSetSlot: the menu's new state id. kAnvilTaken: the levels.
    // kLevelEvent: which. kGrindstoneTaken: what was ground off cost. kEquipped: what is there now can be worn. kCrafted: an item
    u16 value = 0;
    // kDrop: what; kInventorySlot, kSetSlot: what the slot holds at that moment; kEquipSound: whose sound it is, or none
    ItemStack stack;

    static Effect drop(ItemStack s, bool thrown_from_hand, bool client_predicted) {
        return {kDrop, thrown_from_hand, client_predicted, 0, 0, std::move(s)};
    }
    // (Of a sound that nobody has registered - a patch's - the stack goes along: 65535, and it is asked then.)
    static Effect equip_sound(const ItemStack& now) {
        const u32 id = item::equip_sound(now).id;
        return {kEquipSound, false, false, 0, static_cast<u16>(id), id == item::Sound::kNone ? now : ItemStack{}};
    }
    static Effect inventory_slot(u32 index, ItemStack now) {
        return {kInventorySlot, false, false, static_cast<u8>(index), 0, std::move(now)};
    }
    static Effect furnace_taken() { return {kFurnaceTaken, false, false, 0, 0, {}}; }
    static Effect anvil_taken(i32 cost) {
        return {kAnvilTaken, false, false, 0, static_cast<u16>(std::clamp(cost, 0, 0xFFFF)), {}};
    }
    static Effect crafted(u32 item, u32 count) {
        return {kCrafted, false, false, static_cast<u8>(count), static_cast<u16>(item), {}};
    }
    static Effect bundle_sound(u32 sound_event) { return {kBundleSound, false, false, 0, static_cast<u16>(sound_event), {}}; }
    static Effect mount_gear(u32 equip_slot, Gear how) {
        return {kMountGear, false, false, static_cast<u8>(equip_slot), static_cast<u16>(how), {}};
    }
    static Effect station(Kind kind, u32 value) { return {kind, false, false, 0, static_cast<u16>(value), {}}; }
    static Effect set_slot(u32 container, u32 state, ItemStack now) {
        return {kSetSlot, false, false, static_cast<u8>(container), static_cast<u16>(state), std::move(now)};
    }
};
using Effects = std::vector<Effect>;

// net.minecraft.world.entity.player.Inventory
struct Inventory {
    ItemStack items[inv::kSize];
    u8 selected = 0;  // hotbar slot in the main hand
    // How often the stack in the main hand was put elsewhere whole - into the other hand, another slot, a stand, out of a
    // creative player's inventory - and not used up, dropped or split where it was. A stack is an object in vanilla, and who kept
    // the one it saw there can tell the two apart when the hand is empty (ShowTradesToPlayer: what it shows for the one, it shows
    // on).
    u32 hand_moved = 0;

    ItemStack& selected_item() { return items[selected]; }
    const ItemStack& selected_item() const { return items[selected]; }
    i32 free_slot() const;                                    // getFreeSlot: among 0..35, -1 if none
    i32 slot_with_remaining_space(const ItemStack& s) const;  // getSlotWithRemainingSpace
    i32 find_matching(const ItemStack& s) const;              // findSlotMatchingItem
    i32 suitable_hotbar_slot() const;                         // getSuitableHotbarSlot
    // add(slot, stack): into `slot`, or wherever it fits for slot -1. Takes what it placed off
    // `stack`. `infinite` is Player.hasInfiniteMaterials(): what does not fit is destroyed.
    bool add(i32 slot, ItemStack& stack, bool infinite);
    // placeItemBackInInventory(stack, Prediction.SERVER_ONLY): all of it, dropping what does not fit.
    void place_back(ItemStack stack, bool infinite, Effects& fx);
    // ...(stack, false, SERVER_ONLY): its client is not told of it at once ("shouldSendSetSlotPacket"). `stack` is empty then -
    // but for what was dropped, which vanilla leaves in it.
    void put_back(ItemStack& stack, bool infinite, Effects& fx, bool tell = false);
    void pick_slot(i32 slot);        // pickSlot
    void add_and_pick(ItemStack s);  // addAndPickItem
};

// "stack.getItem() instanceof BundleItem"
inline bool is_bundle(const ItemStack& s) { return !s.empty() && s.info().kind == proto::gen::item_kind::kBundle; }

// WrittenBookContent.resolveForItem (server/items/books.cpp). True: it was not resolved, and is now. `page`: what puts in the
// places of a page's scores what they are now (Game::Scores::resolve), called for the pages that have any; without one they stay.
bool resolve_book(ItemStack& book, const std::function<void(std::vector<u8>& component)>& page = {});

// The containers behind the menu that is open - resolved by the caller for each operation,
// never kept: a chest's stacks live in a store that grows.
struct Containers {
    ItemStack* chest[2] = {nullptr, nullptr};  // ChestMenu: 27 stacks each; [1] is the second half of a double chest
    Furnace* furnace = nullptr;                // FurnaceMenu
    Chest* crafter = nullptr;                  // CrafterMenu: the crafter whose nine stacks chest[0] is
    // BrewingStandMenu, LecternMenu, BeaconMenu, JukeboxMenu: the numbers the menu shows - of the block entity whose stacks
    // chest[0] is (Chest::num: a brewing stand's four, a lectern's page), of a beacon (Beacon::data: its levels and effects), of
    // the jukebox under the chest (Chest::num: the slot of its playlist).
    const i32* numbers = nullptr;
    const item::CraftWorld* world = nullptr;  // CrafterMenu: the level whose maps a crafter's grid may extend
    // HorseInventoryMenu: whose it is - chest[0] is what it carries, if anything -, what it wears, by EquipmentSlot
    // (Cold::worn), and which of those slots its class lets be used now (canUseSlot; a bit each).
    ItemStack* worn = nullptr;
    u32 mount_type = 0;
    u8 mount_slots = 0;
    item::Offers* offers = nullptr;  // MerchantMenu: what its merchant sells
};

// What a menu asks of the world it is in (ContainerLevelAccess.execute): the maps of a cartography table and of a
// crafting grid. item::CraftWorld's map_facts is MapItem.getSavedData(stack, level): false for a stack whose map there
// is none of.
struct MenuWorld : item::CraftWorld {
    // Item.onCraftedBy(stack, player) - MapItem's: the map a stack was marked to become (MAP_POST_PROCESSING).
    void (*crafted)(void* game, ItemStack& stack) = nullptr;
    u32 player = 0;  // that player's row: whose menu asks (Game::menu_ctx says it before each operation)
    // RecipeCraftingHolder.setRecipeUsed(player, recipe): may that player make what the recipe makes? (The rule
    // limited_crafting.)
    bool (*may_make)(void* game, u32 player, RecipeNumber recipe) = nullptr;
};

class Menu {
  public:
    static constexpr u32 kContainerId = 0;  // of the player's own menu

    // Which menu is open (AbstractContainerMenu's subclasses).
    enum class Kind : u8 {
        kInventory,
        kChest,
        kFurnace,
        kCrafting,
        kAnvil,
        kBrewing,
        kLectern,  // (LecternMenu: one slot, the book, and no slots of the inventory at all)
        kBeacon,   // (BeaconMenu: the payment - the menu's own, as a station's inputs are - and the beacon's three numbers)
        // (EnchantmentMenu: the item and the lapis - the menu's own - and ten numbers of its own: server/blocks/enchanting.hpp)
        kEnchantment,
        kMount,     // (HorseInventoryMenu: the saddle, the armour, and what the chest holds: server/mobs/mob_horse.cpp)
        kMerchant,  // (MerchantMenu: what is paid with and what is bought are the menu's own: server/items/merchant_menu.cpp)
        kStonecutter,
        kLoom,
        kGrindstone,
        kSmithing,
        kCartography
    };
    static constexpr bool station(Kind k) { return k >= Kind::kStonecutter; }

    struct Ctx {
        bool creative;  // hasInfiniteMaterials() / isCreative()
        Effects& fx;
        Containers c = {};
        i32 level = 0;  // Player.experienceLevel: what an anvil's result may cost
        const MenuWorld* w = nullptr;
        u32 shelves = 0;  // of an open EnchantmentMenu: the bookshelves around its table (Game::enchanting_shelves)
        // The recipes its client goes by (RecipeBook::client_of): what it lists for the input of a stonecutter. Null: this
        // thread's.
        const std::shared_ptr<const item::Recipes>* recipes = nullptr;
    };

    Inventory inv;
    ItemStack craft[4];  // the 2x2 grid of the player's own menu, row by row
    ItemStack carried;   // on the cursor of the menu that is open

    Kind kind() const { return kind_; }
    u32 container_id() const { return kind_ == Kind::kInventory ? kContainerId : container_id_; }
    i32 slot_count() const;
    u32 chest_rows() const { return rows_; }

    // The stack in a slot of the open menu. For a slot of a chest or a furnace: through the
    // Containers the last operation was given, so only while those still stand.
    ItemStack& at(i32 slot);
    const ItemStack& at(i32 slot) const { return const_cast<Menu*>(this)->at(slot); }
    // The slot of the player's own menu showing an inventory index, -1 for 41 and 42
    // (AbstractContainerMenu.findSlot).
    static i32 slot_of(u32 inventory_index);

    // ---- opening and closing
    // ServerPlayer.openMenu's new menu: a ChestMenu of `rows` rows, a FurnaceMenu, a
    // CraftingMenu. The player's own menu must be the one open (close() first).
    // (`slots`: of a ChestMenu's kin whose container is no rows of nine - a hopper's five.)
    // (`rows` of a HorseInventoryMenu: the columns of its chest, each of three.)
    // (`shulker`: a ShulkerBoxMenu - ShulkerBoxSlot.mayPlace: no shulker box goes into its 27.)
    void open(Kind kind, u32 container_id, u32 rows = 0, u32 slots = 0, bool crafter = false, bool shulker = false);
    // CrafterMenu: a ChestMenu of nine slots in all but a slot behind the inventory's that shows what the nine make,
    // slots that can be shut, and ten numbers (CrafterBlockEntity.containerData).
    bool crafter() const { return kind_ == Kind::kChest && crafter_; }
    // JukeboxMenu: the ChestMenu of three rows of a chest that stands on a jukebox, which shows one number more - the slot its
    // playlist has come to. Said of a menu that has just been opened.
    void over_jukebox() { jukebox_ = true; }
    bool jukebox() const { return kind_ == Kind::kChest && jukebox_; }
    // How many of Containers::numbers' numbers the open menu shows (ContainerData.getCount).
    u32 numbers_shown() const {
        return kind_ == Kind::kBrewing                       ? 4
               : kind_ == Kind::kLectern || jukebox() ? 1
               : kind_ == Kind::kBeacon                      ? 3
                                                             : 0;
    }
    // BeaconMenu.paymentSlot: what was paid with, while the menu is open.
    ItemStack& payment() { return table_[0]; }
    // An EnchantmentMenu that opens: its seed is the player's, and nothing is offered yet (its costs 0, its clues
    // -1: the DataSlots as the constructor leaves them).
    void open_enchantment(i32 seed);
    // ...its two slots (the item, the lapis) and its ten numbers (enchanting::kCost ..).
    ItemStack& enchant_slot(u32 i) { return table_[i]; }
    i32* enchant_numbers() { return enchant_; }
    // Container.setItem of its two: the stack, then slotsChanged.
    void set_enchant_slot(u32 i, ItemStack s, const Ctx& cx) {
        table_[i] = std::move(s);
        enchant_changed(cx);
    }
    // EnchantmentMenu.slotsChanged: what the item in it is offered now (server/blocks/enchanting.hpp).
    void enchant_changed(const Ctx& cx);
    static constexpr u32 kCrafterData = 10;
    // ServerPlayer.doCloseContainer: AbstractContainerMenu.removed of the open menu - the cursor
    // (and a crafting grid) go back into the inventory, or out into the world - after which the
    // player's own menu is the open one again and knows what the client holds of the inventory.
    void close(const Ctx& cx);
    // Player.remove, of a player who has disconnected: inventoryMenu.removed, then
    // doCloseContainer. Nothing goes back into the inventory - that has been saved by now
    // (PlayerList.remove) - so both cursors and the crafting grids are dropped
    // (dropOrPlaceInInventory), and the player's own menu is what is left.
    void leave(Effects& fx);
    // ...and of who comes back from the dead (ServerPlayer.restoreFrom(old, false): a new inventory, a new menu): nothing is left
    // in it, whatever its client has had put away since what it carried fell.
    void forget();
    // InventoryMenu.removed, of a player that stays one - it changes dimension (Player.remove(CHANGED_DIMENSION),
    // before doCloseContainer): the cursor of its own menu and its crafting grid go back into the inventory,
    // whichever menu is open (dropOrPlaceInInventory: placed, and what does not fit dropped).
    void own_removed(const Ctx& cx);
    // AbstractContainerMenu.stateId of the player's own menu: its client counts along, across a change of
    // dimension too (the same InventoryMenu).
    u32 own_state_id() const { return own_.state_id; }
    void set_own_state_id(u32 id) { own_.state_id = id; }

    // ---- what packets do
    // AbstractContainerMenu.clicked. False where vanilla's code runs into an exception (a slot
    // index it never checked): the sender is to be disconnected.
    bool click(i32 slot, i32 button, u32 input, const Ctx& cx);
    // AbstractContainerMenu.clickMenuButton: a recipe of the stonecutter, a pattern of the loom. True if the menu
    // took it (and is to say what changed).
    bool button(i32 id, const Ctx& cx);
    // AbstractContainerMenu.setSelectedBundleItemIndex: which of the stacks in the bundle in `slot` its holder has picked.
    void pick_in_bundle(i32 slot, i32 index, const Containers& c);
    // handleSetCreativeModeSlot: Slot.setByPlayer on a slot of the player's own menu, whichever
    // menu is open; the client has the stack already.
    void set_creative(i32 slot, ItemStack stack, const Ctx& cx);
    // ServerPlayer.drop(all): one of, or all of, the stack in hand; the client predicted the loss.
    ItemStack take_from_hand(bool all);
    // handlePlayerAction SWAP_ITEM_WITH_OFFHAND
    void swap_hands(const Ctx& cx);
    // ServerGamePacketListenerImpl.tryPickItem: bring `stack` into the hand - by selecting or
    // moving the one already in the inventory, else (creative) by making it.
    void pick(const ItemStack& stack, bool creative);
    // Inventory.clearOrCountMatchingItems(predicate, countingOnly, amountToRemove, inventoryMenu.getCraftSlots()):
    // of the stacks `matches` takes - in the inventory's 43 slots in their order, in the 2x2 grid of the player's
    // own menu, on the cursor of the menu that is open - how many items there are, or (unless `counting`) that
    // many taken away, `limit` at the most (-1: all of them). A cell of the grid that this empties says so
    // at once (TransientCraftingContainer.setItem): the grid's result goes out as fx.
    template <class Matches>
    u32 clear_matching(const Matches& matches, bool counting, i32 limit, const Ctx& cx);
    // InventoryMenu.slotsChanged: what the player's own grid makes now, into its result slot and to the client at
    // once - whichever menu is open.
    void own_grid_changed(const Ctx& cx);

    // handleSelectTrade, of the merchant's menu that is open: MerchantMenu.setSelectionHint and tryMoveItems - what lies in it
    // goes back into the inventory, and what the offer asks for comes out of it. `selection`: any number.
    void select_trade(i32 selection, const Ctx& cx);
    void forget_trade();
    void update_trade(const Ctx& cx) {  // MerchantMenu.updateSellItem: the offers are other than they were
        c_ = cx.c;
        trade_changed(cx);
    }

    // Is the menu that is open one with a recipe book (a RecipeBookMenu)?
    bool has_book() const { return kind_ == Kind::kInventory || kind_ == Kind::kCrafting || kind_ == Kind::kFurnace; }
    // RecipeBookMenu.handlePlacement, of one that has: the recipe - row `row` of `table` - laid into its grid out of the
    // inventory, once more or (`all`: useMaxItems) as often as there is enough for; what lay there goes back first. True: there
    // is not enough (PLACE_GHOST_RECIPE).
    bool place_recipe(item::RecipeTable table, u32 row, bool all, const Ctx& cx);
    // The recipes are others: what made the results that lie here is known by the row it has now - what lies there stays as it is
    // until the grid changes, and says when it is taken what it was made by, as vanilla's holder of a recipe does.
    void follow_recipes(const Renumbering& to);

    // AnvilMenu.setItemName, of the anvil that is open: the name its result is to have (what the client's text
    // field says; nothing: the item's own). False: one that is too long, or the name it had already.
    bool rename(std::string_view name, const Ctx& cx);
    i32 anvil_cost() const { return anvil_cost_; }  // AnvilMenu.cost: the levels the result costs, 0 for no result
    static constexpr u32 kMaxNameLength = 50;       // AnvilMenu.MAX_NAME_LENGTH, in UTF-16 units

    // ---- what the client knows (ContainerSynchronizer, RemoteSlot), of the open menu
    // sendAllDataToRemote: container_set_content with everything, then the data values.
    void send_all(base::ByteBuf& out, i32 threshold, const Containers& c = {});
    // broadcastChanges: container_set_slot / set_cursor_item / container_set_data for what
    // differs from what the client is known to hold. (Where all of the menu is owed: all of it.)
    void send_changes(base::ByteBuf& out, i32 threshold, const Containers& c = {});
    // broadcastFullState, put off: the client is to be told all of that menu, but once for however many packets asked for
    // it - by the next send_changes (Game::resend_menu says when that is). What a client is left with is the last whole menu it
    // is told, whatever came before it; and that says what the menu holds then.
    void owe_all() { sync().owed = true; }
    void owe_all(u32 container) {  // (of the one that is numbered so - if it is open still)
        if (container == container_id())
            owe_all();
        else if (container == kContainerId)
            own_.owed = true;
    }
    bool owed() const { return own_.owed || open_.owed; }
    // How many bytes of slots its client was told of late: each is counted as it is written, and the caller takes off what
    // time has forgiven.
    u64 told(u64 forgiven) { return told_ -= std::min(told_, forgiven); }
    void tell(const ItemStack& s) { told_ += proto::item_bound(item::view(s)); }  // (public for a slot that an Effect tells)
    void tell_bytes(usize n) { told_ += n; }  // ...and what else of the menu it is told: a merchant's offers
    // What a crafting grid, an anvil, a station or a crafter's screen makes is made anew with every change of what lies in it,
    // and has the components of that copied into it. How many bytes of them a click on `slot` (a button, a name: -1) may find
    // there, or lay there from the cursor; and how many were copied so since this was last asked.
    u32 at_work(i32 slot, const Containers& c = {});
    u32 own_at_work(i32 slot) const;  // ...of the player's own menu, whichever is open
    u64 worked() { return std::exchange(worked_, 0); }
    // A grid of this menu's was once held against more recipes than the jar's ever are (a pack's may be thousands that name one
    // item): from then on each click asks first whether its player has paid for the last ones, heavy stacks or none.
    static constexpr u64 kLongLook = 1u << 13;  // item::recipe_steps
    static constexpr u32 kLookStep = 16;        // ...and what one of those is paid for as, in bytes of components
    bool looks_long() const { return looks_long_; }
    // A click that is not done ends the drag it is of: what is left of that would swallow the next one (click: resetQuickCraft).
    void end_drag() { reset_quickcraft(); }
    // The same for the player's own menu while another one is open (handleSetCreativeModeSlot).
    void send_own_changes(base::ByteBuf& out, i32 threshold);
    // RemoteSlot.force / receive: the client now holds `stack` there - or, after a click it
    // predicted, something this server could not verify.
    void remote_is(i32 slot, const ItemStack& stack);
    void remote_is_unknown(i32 slot);
    void remote_carried_is(const ItemStack& stack);
    void remote_carried_is_unknown();
    void own_remote_is_unknown(i32 slot);  // a slot of the player's own menu
    u32 state_id() const { return sync().state_id; }

    // ---- what its player is found to have: ServerPlayer's ContainerListener (Game::Criteria::look)
    // AbstractContainerMenu.triggerSlotListeners, of the slots of the open menu - `own`: of the player's own, whichever is open -
    // that are the player's inventory's ("slot.container == player.getInventory()"), one after the other: `found(stack)`, of a
    // copy, where another stack is than when that slot was last looked at. A menu that opens has looked at none of its slots yet
    // (`lastSlots`), and hands on what it has seen as it closes (transferState): so what is seen of the 36 slots that all of them
    // have is kept once, and is nothing again where one opens.
    template <class Found>
    void look(bool own, const Found& found) {
        // (The slots of the own menu: head, chest, legs, feet; the 36 as every menu has them; the off hand.)
        constexpr u32 kWorn = 4;
        own |= kind_ == Kind::kInventory;
        if (!own && kind_ == Kind::kLectern) return;
        for (u32 i = own ? 0 : kWorn; i < kWorn + inv::kItems + (own ? 1 : 0); ++i) {
            const u32 index = i < kWorn                 ? inv::kHead - i
                              : i < kWorn + inv::kItems ? (i - kWorn + inv::kHotbarSize) % inv::kItems
                                                        : inv::kOffhand;
            if (LIKELY(item::matches(seen_[index], inv.items[index]))) continue;
            const ItemStack now = seen_[index] = inv.items[index];
            found(now);
        }
    }
    void forget_looks() {  // a new InventoryMenu's
        for (ItemStack& s : seen_) s = {};
    }
    void looked_at_all() { std::copy_n(inv.items, std::size(seen_), seen_); }  // ...of one that has come from another dimension

  private:
    // The kinds of slot there are (Slot and its subclasses).
    // (kShown: NonInteractiveResultSlot - what a crafter would make, to look at.)
    // (kCombine, kCombined: an ItemCombinerMenu's input slots, whose every change makes the result anew, and its
    // result slot, which gives only what its taker can pay for.)
    // (kStationIn, kStationOut: what a station is given, and what it makes of that.)
    // (kBottle, kReagent, kBrewFuel: BrewingStandMenu's PotionSlot, IngredientsSlot and FuelSlot. kBook: a lectern's.)
    enum class SlotKind : u8 {
        kResult,
        kCraft,
        kArmor,
        kPlain,
        kOffhand,
        kInput,
        kFuel,
        kOutput,
        kShown,
        kCombine,
        kCombined,
        kStationIn,
        kStationOut,
        kBottle,
        kReagent,
        kBrewFuel,
        kBook,
        kPayment,      // BeaconMenu.PaymentSlot
        kEnchantItem,  // EnchantmentMenu's first slot: one item - its container's setChanged is the menu's slotsChanged
        kLapis,        // ...and its second: lapis lazuli
        kGear,         // HorseInventoryMenu's first two: ArmorSlots, of what the mount wears
        kTradeIn,      // MerchantMenu's first two: Slots over a MerchantContainer, whose every change works its result out anew
        kTradeOut      // ...and its MerchantResultSlot
    };

    // What one AbstractContainerMenu has of its own: what its client holds, where it is in a
    // drag.
    struct Sync {
        ItemStack remote[menu_slot::kMax];
        ItemStack remote_carried;
        u64 known[2] = {0, 0};  // bit = slot: remote[slot] is what the client holds
        bool carried_known = false;
        bool owed = false;  // all of it is to be told again (owe_all)
        u32 state_id = 0;
        i32 remote_data[kCrafterData] = {};  // (a furnace's four, a crafter's ten)
        // A drag over several slots (QUICK_CRAFT) arrives as start, one click per slot, end.
        u64 quickcraft_slots[2] = {0, 0};
        u8 quickcraft_status = 0;
        i8 quickcraft_type = -1;
    };

    Sync& sync() { return kind_ == Kind::kInventory ? own_ : open_; }
    const Sync& sync() const { return kind_ == Kind::kInventory ? own_ : open_; }
    SlotKind kind_of(i32 slot) const;
    i32 inventory_base() const;  // the first slot of the 27 + 9 inventory slots every menu ends with (own: 9)

    // Slot behaviour.
    u32 slot_limit(i32 slot) const;                                                          // Slot.getMaxStackSize()
    u32 max_for(i32 slot, const ItemStack& s) const;                                         // Slot.getMaxStackSize(stack)
    bool may_place(i32 slot, const ItemStack& s) const;                                      // Slot.mayPlace
    bool may_pickup(i32 slot, const Ctx& cx) const;                                          // Slot.mayPickup
    void set(i32 slot, ItemStack s, const Ctx& cx);                                          // Slot.set: Container.setItem
    void set_by_player(i32 slot, ItemStack s, const Ctx& cx);                                // Slot.setByPlayer(stack)
    ItemStack remove(i32 slot, u32 amount, const Ctx& cx);                                   // Slot.remove: Container.removeItem
    bool try_remove(i32 slot, u32 amount, u32 max_amount, const Ctx& cx, ItemStack& taken);  // Slot.tryRemove
    ItemStack safe_take(i32 slot, u32 amount, u32 max_amount, const Ctx& cx);                // Slot.safeTake
    ItemStack safe_insert(i32 slot, ItemStack input, u32 amount, const Ctx& cx);             // Slot.safeInsert
    void on_take(i32 slot, const Ctx& cx, ItemStack* taken = nullptr);                       // Slot.onTake(player, taken)
    // ...with what is counted of it: `picked` is what vanilla hands to onTake, `taken` the same stack where it lies by now.
    void taken_out(i32 slot, const Ctx& cx, const ItemStack& picked, ItemStack* taken = nullptr);
    // checkTakeAchievements of the three result slots that count what is taken (ResultSlot, FurnaceResultSlot,
    // MerchantResultSlot), and which those are.
    static bool counts_taken(SlotKind k) { return k == SlotKind::kResult || k == SlotKind::kOutput || k == SlotKind::kTradeOut; }
    void check_take(SlotKind kind, const ItemStack& picked, const Ctx& cx);
    bool quick_replace(i32 slot, const ItemStack& s) const;  // canItemQuickReplace(slot, stack, true)
    void equip_hook(u32 equip_slot, const ItemStack& old, const ItemStack& now, const Ctx& cx);  // LivingEntity.onEquipItem
    void moved_whole(const ItemStack& place) { inv.hand_moved += &place == &inv.selected_item(); }
    // slotsChanged(craftSlots): CraftingMenu.slotChangedCraftingGrid. `hint`: its recipeHint
    void grid_changed(const Ctx& cx, u32 hint = item::kNoRecipe);
    // ResultContainer.awardUsedRecipes: what recipe made the result that is taken, and is so no more.
    void award_used(item::RecipeTable table, std::span<const ItemStack> items, const Ctx& cx);
    // ServerPlaceRecipe (server/records/place_recipe.cpp), of the cells first .. first + n of the menu that is open.
    bool grid_can_be_cleared(i32 first, i32 n) const;
    void clear_grid(i32 first, i32 n, const Ctx& cx);
    void lay_recipe(StackedItems& have, const item::Placement& needs, bool there, bool all, i32 first, u32 side, const Ctx& cx);
    i32 move_to_grid(i32 slot, u32 item, i32 count, const Ctx& cx);
    void anvil_changed(const Ctx& cx);  // slotsChanged(inputSlots): AnvilMenu.createResult (server/blocks/anvil.cpp)
    void anvil_taken(const Ctx& cx);    // AnvilMenu.onTake
    // MerchantContainer.updateSellItem: what the two slots buy now. trade_pays: MerchantResultSlot.mayPickup. trade_taken: its
    // onTake (server/items/merchant_menu.cpp).
    void trade_changed(const Ctx& cx);
    bool trade_pays() const;
    void trade_taken(const Ctx& cx, ItemStack* taken);
    void pay_from_inventory(i32 slot, const item::Cost& cost, const Ctx& cx);  // moveFromInventoryToPaymentSlot
    // A click with a bundle on the cursor, or on one (server/items/bundles.cpp). True: that was the click.
    bool bundle_click(i32 slot, bool primary, const Ctx& cx);
    bool bundle_onto(i32 slot, bool primary, const Ctx& cx);
    bool onto_bundle(i32 slot, bool primary, const Ctx& cx);
    void bundle_changed(i32 slot, const Ctx& cx);
    u32 at_bundle(i32 slot) const;  // of such a click: how many bytes of components the two stacks have
    // The slotsChanged of a station: what its inputs make now.
    void station_changed(const Ctx& cx);
    void loom_changed();
    void cartography_changed(const Ctx& cx);
    void stonecutter_result();  // StonecutterMenu.setupResultSlot(selectedRecipeIndex)
    bool has_data() const { return kind_ == Kind::kStonecutter || kind_ == Kind::kLoom || kind_ == Kind::kSmithing; }

    bool move_to(ItemStack& stack, i32 first, i32 end, bool backwards, const Ctx& cx);  // moveItemStackTo
    ItemStack quick_move(i32 slot, const Ctx& cx);                                      // quickMoveStack
    void reset_quickcraft() {
        sync().quickcraft_status = 0;
        sync().quickcraft_slots[0] = sync().quickcraft_slots[1] = 0;
    }
    u32 next_state_id() { return sync().state_id = (sync().state_id + 1) & 32767; }  // incrementStateId
    // Something is made of these. (What is more than copied - a bundle, of which every stack is read, weighed and
    // written - is `times` as much.)
    static constexpr u32 kBundleShare = 8;
    static constexpr u32 kOfferAsked = 32;  // ...and to ask an offer whether two stacks pay for it is as much as so many bytes
    // ...and to lay a recipe into the grid as so many, with a few for each step of the search for what serves which ingredient
    // (place_recipe). The most that any recipe there is comes to, with forty-five kinds of what it takes: 4809 steps, 22 us (the
    // logs of a soul campfire). Of a plain one some six are paid for with a tick.
    static constexpr u32 kPlacing = 16u << 10, kPlacingStep = 8;
    void works(const ItemStack* in, u32 n, u32 times = 1) {
        for (u32 k = 0; k < n; ++k) worked_ += static_cast<u64>(item::patch_bytes(in[k])) * times;
    }
    // ...and every stack that was read of one, as so many bytes, since the count of them was `before`.
    void read_stacks(u64 before) { worked_ += (item::stacks_read - before) * item::kStackReadBytes * kBundleShare; }
    // A grid was looked up, and what that took: recipe_steps was `before`. (Whole bytes, where what is copied counts an eighth.)
    void looked(u64 before) {
        const u64 steps = item::recipe_steps - before;
        if (LIKELY(steps < kLongLook)) return;
        looks_long_ = true;
        worked_ += steps * kLookStep * 8;
    }
    // A shift-click makes as many as it can, each with some ten looks: what is beyond that is left for the next click.
    static constexpr u64 kMostOfAClick = 128u << 20;
    bool too_long() const { return UNLIKELY(looks_long_) && worked_ > kMostOfAClick; }
    void show_made(const Containers& c);  // CrafterMenu.refreshRecipeResult

    Kind kind_ = Kind::kInventory;
    u8 container_id_ = 0;
    u8 rows_ = 0;   // ChestMenu.containerRows
    u8 slots_ = 0;  // ...and how many slots its container has: rows of nine, or a hopper's five
    bool crafter_ = false;
    bool shulker_ = false;
    bool jukebox_ = false;
    ItemStack shown_;         // the last slot of a CrafterMenu
    ItemStack shown_of_[9];   // ...and what the nine held when it was worked out
    Containers c_;            // of the operation in progress, or of the last one
    ItemStack result_;        // slot 0 of the player's own menu
    ItemStack table_[9];      // the 3x3 grid of an open CraftingMenu, row by row - or what a station was given
    ItemStack table_result_;  // ...and its result slot
    // An open AnvilMenu: inputSlots, resultSlots, cost, repairItemCountCost, onlyRenaming, itemName (null until
    // the client names one).
    ItemStack anvil_[2];
    ItemStack anvil_result_;
    i32 anvil_cost_ = 0;
    u32 anvil_repair_count_ = 0;
    bool anvil_only_renaming_ = false, anvil_named_ = false;
    std::string anvil_name_;
    // A station's one DataSlot: the recipe chosen at a stonecutter, the pattern at a loom (-1: none), whether a
    // smithing table's three make nothing (hasRecipeError). A DataSlot begins at 0.
    i32 data_ = 0;
    i32 enchant_[10] = {};   // an open EnchantmentMenu's ten DataSlots (enchanting::kCost ..)
    u32 remove_count_ = 0;   // ...removeCount of a result slot, between Slot.remove and onTake
    i32 trade_hint_ = 0;     // MerchantContainer.selectionHint
    i32 trade_active_ = -1;  // ...activeOffer: which of the merchant's, -1: none
    u16 station_item_ = 0;   // StonecutterMenu.input: the item its recipes were listed for
    // ...recipesForInput: those of that item by these, which hold until another item lies there. A `/reload` in between changes
    // neither this list nor the client's (StonecutterMenu.setupRecipeList is all that sets it, on both sides), so that a button
    // means what its picture shows. Null: the program's own.
    std::shared_ptr<const item::Recipes> cuts_by_;
    u16 patterns_[item::kMaxLoomPatterns] = {};  // LoomMenu.selectablePatterns
    u8 pattern_count_ = 0;
    // ResultContainer.recipeUsed, of the player's own menu and of the one that is open: which recipe made what is in its result
    // slot - of crafting, stonecutting or smithing, by the row (item::kNoRecipe: none).
    u32 used_[2] = {item::kNoRecipe, item::kNoRecipe};
    bool placing_ = false;               // CraftingMenu.placingRecipe
    ItemStack own_carried_;              // the cursor of the player's own menu while another one is open
    ItemStack seen_[inv::kOffhand + 1];  // AbstractContainerMenu.lastSlots, by the inventory's index (look)
    Sync own_;                           // of the player's own menu
    Sync open_;                          // of the chest, furnace or crafting menu that is open
    u64 told_ = 0;                       // bytes of slots written for the client and not yet forgiven (told)
    u64 worked_ = 0;                     // bytes of components copied into what was made (worked)
    bool looks_long_ = false;
};

template <class Matches>
u32 Menu::clear_matching(const Matches& matches, bool counting, i32 limit, const Ctx& cx) {
    u32 count = 0;
    // ContainerHelper.clearOrCountMatchingItems(stack, ...): all of a stack, or what is still to be taken
    // ("amountToRemove - count": a limit of -1 stays below zero however many were taken). What it
    // empties is EMPTY from then on (Container.setItem, setCarried).
    const auto take = [&](ItemStack& s) -> u32 {
        if (s.empty() || !matches(s)) return 0;
        if (counting) return s.count();
        const i64 left = static_cast<i64>(limit) - count;
        const u32 n = left < 0 ? s.count() : static_cast<u32>(std::min<i64>(left, s.count()));
        s.shrink(n);
        if (s.empty()) s = {};
        return n;
    };
    for (ItemStack& s : inv.items) count += take(s);
    for (ItemStack& cell : craft) {
        const u32 n = take(cell);
        count += n;
        if (n > 0 && cell.empty()) own_grid_changed(cx);
    }
    return count + take(carried);
}

}  // namespace server
