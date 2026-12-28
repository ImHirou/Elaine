// SPDX-License-Identifier: GPL-3.0-or-later
// The slots of the game: Entity.getSlot(int) of every class that has any, and Container.getSlot(int) of a block's. This is the
// one way a line of a command reads or sets what somebody carries by a slot's number (item/slot_range.hpp has their names), with
// all that setting it sets off: what is put on is heard, a chest changes the donkey's inventory, a jukebox plays.
//
// A class of mob that carries stacks of its own says where they lie by its hook ClassHooks::slots (docs/conventions/mob-ai.md):
// they are its slots from 300 on. All else that has slots is a case in slots.cpp.
#pragma once

#include "server/game.hpp"
#include "server/items/slot_source.hpp"

namespace server {

struct Game::Slots {
    // Stacks as they go from one dimension's game to another (a patch is its thread's own): how many, and each as it is on disk.
    // False - and `out` empty -: they are more than `most` bytes together. (One may be a mebibyte, and lie in many slots.)
    static constexpr usize kMostPacked = usize{16} << 20;
    static bool pack(const std::vector<ItemStack>& stacks, std::vector<u8>& out, usize most = kMostPacked);
    static void unpack(std::span<const u8> bytes, std::vector<ItemStack>& out);  // appended

    // Whose they are is found again by its slot in the entity table at every question: what is set may move the rows.
    struct OfEntity final : SlotHolder {
        OfEntity(Game& game, u32 its) : g(game), slot(its) {}
        bool has(i32 number) override;
        ItemStack get(i32 number) override;
        bool set(i32 number, ItemStack stack) override;
        bool changed_within(i32 number, ItemStack stack) override;

      private:
        enum Of : u8 {
            kNowhere,
            kCursor,        // containerMenu.getCarried
            kCraft,         // InventoryMenu.getCraftSlots
            kInventory,     // Player.inventory, without what is worn
            kEnderChest,    // Player.enderChestInventory
            kEquipment,     // LivingEntity's
            kChestOfMount,  // AbstractChestedHorse: whether it has a chest
            kHold,          // a mount's inventory; ContainerEntity's stacks
            kCarried,       // ClassHooks::slots
            kTheItem,       // ItemEntity, ItemFrame, AbstractArrow, Fireball: the one stack it is, shows, or is picked up as
        };
        struct Place {
            Of of = kNowhere;
            u32 index = 0;
        };
        Place place(u32 row, i32 number) const;
        ItemStack* stack_at(u32 row, Place p);  // where it lies, of those that lie anywhere

        Game& g;
        u32 slot;
    };
    // A block's: of a double chest the half that stands there.
    struct OfBlock final : SlotHolder {
        OfBlock(Game& game, proto::BlockPos at) : g(game), pos(at) {}
        // BlockItemAccessor.getContainer: the block entity there is a Container. (Looked into: its loot table is rolled.)
        enum Is : u8 {
            kContainer,
            kNone,
            kPending,  // it names a loot table with a map to somewhere that is still looked for (Game::unpack_loot)
        };
        // `make`: one that should be there and is not is made (block_entity_at) - not where stacks are being filled, for those
        // may lie in one that would move.
        Is look(bool make = true);
        bool has(i32 number) override;
        ItemStack get(i32 number) override;
        bool set(i32 number, ItemStack stack) override;
        bool changed_within(i32 number, ItemStack stack) override;
        bool takes(i32 number, const ItemStack& stack);  // Container.canPlaceItem (server/redstone/hoppers.cpp)
        // All it holds, to look at, and whose it is: the block's kind and its entry. Empty: it is none any more.
        std::span<ItemStack> stacks(u32& kind, u32& entry);

      private:
        Game& g;
        proto::BlockPos pos;
    };
};

}  // namespace server
