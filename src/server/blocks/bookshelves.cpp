// SPDX-License-Identifier: GPL-3.0-or-later
// The chiseled bookshelf. Ports of (26.3), each function naming the method it follows:
//   ChiseledBookShelfBlock (useItemOn, useWithoutItem, addBook, removeBook, getAnalogOutputSignal),
//   ChiseledBookShelfBlockEntity (updateState, setItem, removeItem), SelectableSlotContainer (getHitSlot)
//
// Six books, two rows of three. A click on its front with a book (#bookshelf_books) puts it into the sixth that
// was hit, an empty hand takes the one that is there; its state says which sixths hold one, and a comparator
// reads the one that was touched last. The stacks are a Chest's (chest_kind): what a hopper fills and empties
// (one book a slot, books alone), what spills when the block goes, what is written with the chunk; the slot
// that was touched last is Chest::num[kLastSlot].
#include <cmath>

#include "item/food.hpp"
#include "server/game.hpp"
#include "server/redstone/redstone.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace shelf = proto::gen::props::chiseled_bookshelf;

namespace {

u32 bookshelf_facing(BlockState s, const BlockInfo& info) {
    return world::kNorth + (s - info.first_state) / shelf::kFacingStride;
}
// (slot_N_occupied: a bit a slot, the first slot's the widest stride; "true" comes first.)
bool occupied(BlockState s, const BlockInfo& info, u32 slot) {
    return ((s - info.first_state) / (shelf::kSlot0OccupiedStride >> slot)) % 2 == 0;
}

// SelectableSlotContainer.getHitSlot, of two rows of three: the sixth of the front that was hit, counted from the
// top left of who looks at it - or none, for a click on another face.
bool hit_slot(const sb::UseItemOn& u, u32 facing, u32& slot) {
    if (u.direction != facing) return false;
    // ("hitResult.getLocation().subtract(hitBlockPos)", with the block before the face: floats that became doubles.)
    const BlockPos before{u.pos.x + world::kStepX[u.direction], u.pos.y, u.pos.z + world::kStepZ[u.direction]};
    const double x = (static_cast<double>(u.pos.x) + static_cast<double>(u.cursor_x)) - static_cast<double>(before.x);
    const double y = (static_cast<double>(u.pos.y) + static_cast<double>(u.cursor_y)) - static_cast<double>(before.y);
    const double z = (static_cast<double>(u.pos.z) + static_cast<double>(u.cursor_z)) - static_cast<double>(before.z);
    const float along = facing == world::kNorth   ? static_cast<float>(1.0 - x)
                        : facing == world::kSouth ? static_cast<float>(x)
                        : facing == world::kWest  ? static_cast<float>(z)
                                                  : static_cast<float>(1.0 - z);
    // getSection(coordinate, sections)
    const auto section = [](float coordinate, i32 sections) {
        const float pixel = coordinate * 16.0f, size = 16.0f / static_cast<float>(sections);
        return static_cast<u32>(std::clamp(static_cast<i32>(std::floor(pixel / size)), 0, sections - 1));
    };
    const u32 row = section(1.0f - static_cast<float>(y), 2), column = section(along, 3);
    slot = column + row * 3;
    return true;
}

}  // namespace

// ChiseledBookShelfBlockEntity.updateState: the slot is the one touched last, and the block says which slots hold
// a book - "setBlockAndUpdate", which is how what stands beside it hears of the book.
void Game::bookshelf_slot_changed(BlockPos pos, u32 slot) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const BlockInfo& info = world::block_info_of(state);
    if (!ref || (ref->data & kOpaqueBlockEntity) || info.kind != block_kind::kChiseledBookshelf) return;
    Chest& c = chests_[ref->data];
    c.num[Chest::kLastSlot] = static_cast<i32>(slot);
    BlockState now =
        static_cast<BlockState>(info.first_state + (bookshelf_facing(state, info) - world::kNorth) * shelf::kFacingStride);
    for (u32 i = 0; i < kBookshelfSlots; ++i)
        if (c.items[i].empty()) now = static_cast<BlockState>(now + (shelf::kSlot0OccupiedStride >> i));
    world_.mark_dirty(pos.x, pos.z);
    set_block(pos, now);
    game_event(events::kBlockChange, pos, kNone, now);
}

// ChiseledBookShelfBlock.getAnalogOutputSignal: the slot that was touched last, counted from one.
i32 Game::bookshelf_output_signal(BlockPos pos) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return 0;
    return java_add(chests_[ref->data].num[Chest::kLastSlot], 1);  // "blockEntity.getLastInteractedSlot() + 1", of any int
}

// ChiseledBookShelfBlock.useItemOn: a book in either hand goes into the sixth that was hit, if that is empty
// (addBook). Whatever else - TRY_WITH_EMPTY_HAND - is useWithoutItem, the main hand's: the book of that sixth is
// taken (removeBook), into the inventory or, where it has no room, out before its taker.
Game::Used Game::use_bookshelf(u32 pi, BlockPos pos, BlockState state, const BlockInfo& info, const ItemStack& held, u32 hand) {
    Player& p = players_[pi];
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || !using_) return Used::kPass;
    u32 slot = 0;
    const bool hit = hit_slot(*using_, bookshelf_facing(state, info), slot);
    const double x = pos.x + 0.5, y = pos.y + 0.5, z = pos.z + 0.5;
    if (!held.empty() && item::is_bookshelf_book(held.item())) {
        if (!hit) return Used::kPass;
        if (!occupied(state, info, slot)) {
            award_stat(pi, stat::used(held.item()));
            const bool enchanted = held.item() == gen::item::kEnchantedBook;
            chests_[ref->data].items[slot] = held.with_count(1);  // "itemStack.consumeAndReturn(1, player)"
            consume(pi, hand);
            bookshelf_slot_changed(pos, slot);
            play_sound(enchanted ? gen::sound::kBlockChiseledBookshelfInsertEnchanted : gen::sound::kBlockChiseledBookshelfInsert,
                       cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
            return of_item(Used::kSuccess);
        }
    }
    if (hand != cb::SwingAnimation::kMainHand || !hit) return Used::kPass;
    if (!occupied(state, info, slot)) return Used::kConsume;
    ItemStack book = chests_[ref->data].items[slot].take();
    if (!book.empty()) bookshelf_slot_changed(pos, slot);  // (removeItem: "if (!retrievedItem.isEmpty()) updateState(slot)")
    play_sound(book.item() == gen::item::kEnchantedBook && !book.empty() ? gen::sound::kBlockChiseledBookshelfPickupEnchanted
                                                                         : gen::sound::kBlockChiseledBookshelfPickup,
               cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
    // "if (!player.getInventory().add(retrievedBook)) player.drop(retrievedBook, false)"
    if (!p.menu.inv.add(-1, book, p.instabuild())) drop(pi, std::move(book), false, false);
    touch_inventory(pi);
    game_event(events::kBlockChange, pos, pi);
    return Used::kSuccess;
}

}  // namespace server
