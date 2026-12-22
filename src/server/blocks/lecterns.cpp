// SPDX-License-Identifier: GPL-3.0-or-later
// The lectern. Ports of (26.3), each function naming the method it follows:
//   LecternBlock (getStateForPlacement, useItemOn, useWithoutItem, tryPlaceBook, placeBook, resetBookState,
//   signalPageChange, changePowered, updateBelow, tick, affectNeighborsAfterRemoval, getAnalogOutputSignal),
//   LecternBlockEntity (setBook, setPage, onBookItemRemove, getRedstoneSignal, hasBook, getPageCount, resolveBook,
//   preRemoveSideEffects, and its bookAccess: removeItemNoUpdate, stillValid), LecternMenu (clickMenuButton),
//   WrittenBookContent (resolveForItem, markResolved)
//
// One book - a book and quill or a written one - that a click puts on it and whoever clicks it reads: its
// menu is the book and a page, and the buttons of its screen turn the page or take the book. A page that is
// turned makes the lectern give a signal for two ticks; a comparator reads how far through the book it is open.
//
// The book is a Chest's one stack (chest_kind), with the page and the number of pages in Chest::num. No hopper
// reaches it: LecternBlockEntity is no Container.
//
// What is NOT here: statistics; a click on the menu's one slot, which is no slot of its screen
// (server/items/inventory.cpp: Menu::click) - vanilla takes the book for it; the selectors, scores and tags a written book's
// pages may name (WrittenBookContent.resolve) - a text that has them is none this server holds - so that a book that is laid on a
// lectern is only marked resolved.
#include <cmath>

#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace lectern = proto::gen::props::lectern;
namespace comp = item::component;

namespace {

constexpr u32 kEventPageTurn = 1043;  // LevelEvent.SOUND_PAGE_TURN
constexpr i32 kImpulseTicks = 2;      // LecternBlock.PAGE_CHANGE_IMPULSE_TICKS
// LecternMenu's buttons.
constexpr i32 kButtonPrevPage = 1, kButtonNextPage = 2, kButtonTakeBook = 3, kButtonPageJump = 100;

// LecternBlock's state: facing (north, south, west, east), has_book, powered - "true" first.
u32 facing_of(BlockState s, const BlockInfo& info) { return world::kNorth + (s - info.first_state) / lectern::kFacingStride; }
bool flag(BlockState s, const BlockInfo& info, u32 stride) { return (s - info.first_state) / stride % 2 == 0; }
BlockState with_flag(BlockState s, const BlockInfo& info, u32 stride, bool on) {
    return flag(s, info, stride) == on ? s : static_cast<BlockState>(on ? s - stride : s + stride);
}

// LecternBlockEntity.getPageCount: of a written book's content, else of a book and quill's - as their
// StreamCodecs have them (a written book: its title, as it is and perhaps as it was filtered, its author, its
// generation, then the pages; a book and quill: the pages).
i32 page_count(const ItemStack& book) {
    if (book.empty()) return 0;
    if (const item::Patches::Found written = item::effective(book, comp::kWrittenBookContent);
        written.state == item::Patches::State::kSet) {
        Reader r(written.value);
        r.str(32767);
        if (r.u8v() != 0) r.str(32767);
        r.str(32767);
        r.varint();
        const u32 pages = r.varint();
        return r.ok ? static_cast<i32>(pages) : 0;
    }
    if (const item::Patches::Found writable = item::effective(book, comp::kWritableBookContent);
        writable.state == item::Patches::State::kSet) {
        Reader r(writable.value);
        const u32 pages = r.varint();
        return r.ok ? static_cast<i32>(pages) : 0;
    }
    return 0;
}

// LecternBlockEntity.hasBook
bool is_book(const ItemStack& book) {
    return !book.empty() && (item::effective(book, comp::kWritableBookContent).state == item::Patches::State::kSet ||
                             item::effective(book, comp::kWrittenBookContent).state == item::Patches::State::kSet);
}

// LecternBlockEntity.resolveBook -> WrittenBookContent.resolveForItem: a written book that was not resolved yet
// is - `resolved`, the last thing its content says.
void resolve_book(ItemStack& book) {
    if (book.empty()) return;
    const item::Patches::Found written = item::effective(book, comp::kWrittenBookContent);
    if (written.state != item::Patches::State::kSet || written.value.empty() || written.value.back() != 0) return;
    std::vector<u8> value(written.value.begin(), written.value.end());
    value.back() = 1;
    item::PatchBuilder patch(book.patch());
    patch.set(comp::kWrittenBookContent, value);
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) book = ItemStack(book.item(), book.count(), item::sanitized(book.item(), id));
}

}  // namespace

// LecternBlock.getStateForPlacement: its front to its placer - and with a book, where the stack's block entity
// data names one and its placer may use what a game master uses (a creative operator).
BlockState Game::lectern_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block) const {
    const Player& p = players_[pi];
    const ItemStack& held = u.hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    bool has_book = false;
    if (p.instabuild() && p.level >= 2) {
        if (const item::Patches::Found data = item::effective(held, comp::kBlockEntityData);
            data.state == item::Patches::State::kSet) {
            Reader r(data.value);
            r.varint();
            nbt::Doc doc;
            has_book = r.ok && doc.parse({r.p, r.remaining()}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
                       static_cast<bool>(doc.root().get("Book"));
        }
    }
    const u32 facing = world::opposite(horizontal_direction(ents_.yaw[pi])) - world::kNorth;
    return static_cast<BlockState>(block.first_state + facing * lectern::kFacingStride +
                                   (has_book ? 0 : lectern::kHasBookStride) + lectern::kPoweredStride);
}

// LecternBlock.updateBelow: what stands around the block under it hears of a signal that came or went.
void Game::lectern_update_below(BlockPos pos, BlockState state) {
    update_neighbors_at({pos.x, pos.y - 1, pos.z}, world::block_of(state));
}

// LecternBlock.resetBookState: no signal, and the book the block says it has.
void Game::lectern_reset(BlockPos pos, BlockState state, bool has_book, u32 by) {
    const BlockInfo& info = world::block_info_of(state);
    const BlockState now =
        with_flag(with_flag(state, info, lectern::kPoweredStride, false), info, lectern::kHasBookStride, has_book);
    set_block(pos, now);
    game_event(events::kBlockChange, pos, by, now);
    lectern_update_below(pos, state);
}

// LecternBlockEntity.setBook, and what loadAdditional does with a book: resolved, at its first page.
void Game::lectern_set_book(u32 chest, ItemStack book, i32 page) {
    Chest& c = chests_[chest];
    resolve_book(book);
    c.items[0] = std::move(book);
    c.num[Chest::kPageCount] = page_count(c.items[0]);
    c.num[Chest::kPage] = std::min(std::max(page, 0), c.num[Chest::kPageCount] - 1);  // Mth.clamp(page, 0, pageCount - 1)
}

// LecternBlockEntity.setPage: the page, within the book - and one that is another is heard and seen to turn
// (LecternBlock.signalPageChange: a signal for two ticks).
void Game::lectern_set_page(u32 chest, i32 page) {
    Chest& c = chests_[chest];
    const i32 now = std::min(std::max(page, 0), c.num[Chest::kPageCount] - 1);
    if (now == c.num[Chest::kPage]) return;
    c.num[Chest::kPage] = now;
    const BlockPos pos{c.x, c.y, c.z};
    world_.mark_dirty(pos.x, pos.z);
    container_changed(pos);
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind != block_kind::kLectern) return;
    set_block(pos, with_flag(state, info, lectern::kPoweredStride, true));  // changePowered(.., true)
    lectern_update_below(pos, state);
    schedule_tick(pos, state, kImpulseTicks);
    level_event(kEventPageTurn, pos, 0);
}

// LecternBlock.tick: the signal of a turned page is over.
void Game::tick_lectern(BlockState state, BlockPos pos) {
    set_block(pos, with_flag(state, world::block_info_of(state), lectern::kPoweredStride, false));
    lectern_update_below(pos, state);
}

// LecternBlock.affectNeighborsAfterRemoval: one that gave a signal gives none.
void Game::lectern_gone(BlockState old, BlockPos pos) {
    if (flag(old, world::block_info_of(old), lectern::kPoweredStride)) lectern_update_below(pos, old);
}

// LecternBlockEntity.preRemoveSideEffects: the book of a lectern that says it has one lies on top of it, a
// quarter of a block towards its front.
void Game::lectern_removed(u32 chest, BlockState old, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(old);
    if (!flag(old, info, lectern::kHasBookStride)) return;
    const u32 facing = facing_of(old, info);
    const float xo = 0.25f * static_cast<float>(world::kStepX[facing]), zo = 0.25f * static_cast<float>(world::kStepZ[facing]);
    // ("this.getBook().copy()": a menu that is open on it shows the book until it closes.)
    spawn_item(chests_[chest].items[0], (pos.x + 0.5) + static_cast<double>(xo), pos.y + 1.0,
               (pos.z + 0.5) + static_cast<double>(zo), 10);  // setDefaultPickUpDelay
}

// LecternBlockEntity.getRedstoneSignal: how far through the book the open page is - fourteen steps - and one
// for the book.
u32 Game::lectern_output_signal(BlockState state, BlockPos pos) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!flag(state, world::block_info_of(state), lectern::kHasBookStride) || !ref || (ref->data & kOpaqueBlockEntity)) return 0;
    const Chest& c = chests_[ref->data];
    const float progress = c.num[Chest::kPageCount] > 1
                               ? static_cast<float>(c.num[Chest::kPage]) / (static_cast<float>(c.num[Chest::kPageCount]) - 1.0f)
                               : 1.0f;
    return static_cast<u32>(static_cast<i32>(std::floor(progress * 14.0f)) + (is_book(c.items[0]) ? 1 : 0));
}

// The bookAccess's stillValid: the lectern is there, in reach - and holds a book.
bool Game::lectern_has_book(u32 chest) const { return chests_[chest].alive && is_book(chests_[chest].items[0]); }

// LecternBlock.useItemOn: a book (#lectern_books) from either hand goes onto one that has none (placeBook: it
// is heard). useWithoutItem, the main hand's: its screen, of one that has a book - CONSUME of one that has none,
// unless the hand is empty, which passes.
Game::Used Game::use_lectern(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand) {
    Player& p = players_[pi];
    const BlockInfo& info = world::block_info_of(state);
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    const bool ours = ref && !(ref->data & kOpaqueBlockEntity);
    if (!flag(state, info, lectern::kHasBookStride)) {
        if (!held.empty() && item::is_lectern_book(held.item())) {
            if (!ours) return Used::kSuccess;
            ItemStack book = held.with_count(1);  // "book.consumeAndReturn(1, sourceEntity)"
            consume(pi, hand);
            lectern_set_book(ref->data, std::move(book), 0);
            world_.mark_dirty(pos.x, pos.z);
            container_changed(pos);
            lectern_reset(pos, state, true, pi);
            play_sound(gen::sound::kItemBookPut, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
            return Used::kSuccess;
        }
        if (hand != cb::SwingAnimation::kMainHand || held.empty()) return Used::kPass;
        return Used::kConsume;
    }
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    if (!ours) return Used::kSuccess;
    open_menu(pi, Menu::Kind::kLectern, gen::menu::kLectern, title_lectern_, 0);
    p.open_pos = pos;
    p.open_data[0] = ref->data;
    send_menu(pi);
    return Used::kSuccess;
}

// LecternMenu.clickMenuButton, of a lectern's menu that is open and valid (Game::on_container_button): a page
// back, a page on, the book into the hand of who may build, or the page that is named - and what it did goes
// out at once (broadcastChanges).
void Game::lectern_button(u32 pi, i32 button) {
    Player& p = players_[pi];
    const u32 chest = p.open_data[0];
    Chest& c = chests_[chest];
    if (button >= kButtonPageJump) {
        lectern_set_page(chest, button - kButtonPageJump);
    } else if (button == kButtonNextPage) {
        lectern_set_page(chest, c.num[Chest::kPage] + 1);
    } else if (button == kButtonPrevPage) {
        lectern_set_page(chest, c.num[Chest::kPage] - 1);
    } else if (button == kButtonTakeBook) {
        if (!p.may_build()) return;
        // "lectern.removeItemNoUpdate(0)": the book is gone from it, and it says so (onBookItemRemove).
        const BlockPos pos{c.x, c.y, c.z};
        ItemStack book = c.items[0].take();
        c.num[Chest::kPage] = c.num[Chest::kPageCount] = 0;
        if (const BlockState state = world_.block(pos.x, pos.y, pos.z); world::block_info_of(state).kind == block_kind::kLectern)
            lectern_reset(pos, state, false, kNone);
        world_.mark_dirty(pos.x, pos.z);
        container_changed(pos);
        // "if (!player.getInventory().add(book)) player.drop(book, false)"
        if (!p.menu.inv.add(-1, book, p.instabuild())) drop(pi, std::move(book), false, true);
        touch_inventory(pi);
    } else {
        return;
    }
    tell_menu(pi);
}

}  // namespace server
