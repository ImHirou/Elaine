// SPDX-License-Identifier: GPL-3.0-or-later
// Books: what is written into a book and quill, the book it becomes when it is signed, and a written one that is opened in a
// hand.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   ServerGamePacketListenerImpl (handleEditBook, updateBookContents, signBook, filterableFromOutgoing),
//   ServerPlayer.openItemGui, WritableBookItem.use, WrittenBookItem.use, WrittenBookContent (resolveForItem, resolve,
//   isPageTooLarge, markResolved)
//
// A book and quill is written on its client's screen, which says all of its pages when it is closed (edit_book), and a title when
// it is signed. A written one is opened by the server (open_book), whichever item has the component - and is resolved first.
//
// What is NOT here:
//   * the text filter (ServerPlayer.getTextFilter: a server without one passes everything, and then no page has a second form);
//   * the selectors and tags that a page may name (WrittenBookContent.resolve): a text that has them is none this server holds
//     (text/component.hpp). A score in one is resolved (resolve_book, Game::Scores::resolve); any other text comes out of
//     ComponentUtils.resolve as it went in.
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/commands/data_access.hpp"
#include "server/game.hpp"
#include "server/records/scores.hpp"
#include "text/component.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
namespace comp = item::component;
using State = item::Patches::State;

namespace {

// The stack with this value of its component, once it was read as anybody's is (check_value). False: it is as it was.
bool set_component(ItemStack& stack, u32 as, u32 type, const base::ByteBuf& value, u32 without = item::kNoComponent) {
    base::ByteBuf read;
    if (item::check_value(type, {value.data, value.len}, read) != item::Verdict::kOk) return false;
    item::PatchBuilder patch(stack.patch());
    if (without != item::kNoComponent) patch.erase(without);
    patch.set(type, {read.data, read.len});
    item::PatchId id = 0;
    if (patch.build(id) != item::Verdict::kOk) return false;
    stack = ItemStack(as, stack.count(), item::sanitized(as, id));
    return true;
}

void put_string(base::ByteBuf& out, std::string_view s) { out.commit(put_str(out.reserve(str_bound(s)), s)); }
void put_byte(base::ByteBuf& out, u8 v) { *out.reserve(1) = v, ++out.len; }
void put_count(base::ByteBuf& out, u32 v) { out.commit(put_varint(out.reserve(kVarIntMaxBytes), v)); }

}  // namespace

// WrittenBookContent.resolveForItem: a written book that was not resolved yet is - `resolved`, the last thing its content says.
//
// A page is shown with what its scores were when it was: one that would be larger than a page may be (isPageTooLarge, which
// counts the letters of its JSON - here the bytes of its tag) leaves the whole book as it was written.
bool resolve_book(ItemStack& book, const std::function<void(std::vector<u8>&)>& page) {
    if (book.empty()) return false;
    const item::Patches::Found written = item::effective(book, comp::kWrittenBookContent);
    if (written.state != State::kSet || written.value.empty() || written.value.back() != 0) return false;
    std::vector<u8> value(written.value.begin(), written.value.end());
    if (UNLIKELY(page && text::holds_score(value))) {
        Reader in(value);
        const auto skip_string = [&] { in.str(~0u); };
        skip_string();  // title, and the title as a filter left it
        if (in.boolean()) skip_string();
        skip_string();  // author
        in.varint();    // generation
        const u32 pages = in.varint();
        std::vector<u8> shown(value.begin(), value.begin() + (in.p - value.data()));
        bool fits = true;
        const auto component = [&] {
            nbt::Doc doc;
            if (!in.ok || doc.parse({in.p, in.remaining()}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) {
                in.ok = false;
                return;
            }
            const std::span<const u8> tag = in.bytes(doc.size());
            std::vector<u8> text(tag.begin(), tag.end());
            page(text);
            fits &= text.size() <= 32767;  // PAGE_LENGTH
            shown.insert(shown.end(), text.begin(), text.end());
        };
        for (u32 i = 0; i < pages && in.ok; ++i) {
            component();
            const bool filtered = in.boolean();
            shown.push_back(filtered);
            if (filtered) component();
        }
        shown.push_back(0);
        if (in.ok && in.remaining() == 1 && fits) value = std::move(shown);
    }
    value.back() = 1;
    item::PatchBuilder patch(book.patch());
    patch.set(comp::kWrittenBookContent, value);
    item::PatchId id = 0;
    if (patch.build(id) != item::Verdict::kOk) return false;
    book = ItemStack(book.item(), book.count(), item::sanitized(book.item(), id));
    return true;
}

// WritableBookItem.use, WrittenBookItem.use: "player.openItemGui(itemStack, hand)" - ServerPlayer's, which asks what is written
// in it and not which item it is: a book and quill its client has opened by itself. Then it is counted, and SUCCESS: the arm
// swings (Game::on_use_item).
void Game::open_book(u32 pi, u32 hand) {
    Player& p = players_[pi];
    ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (item::effective(held, comp::kWrittenBookContent).state != State::kSet) return;
    // "ResolutionContext.create(this.createCommandSourceStack())": whoever a selector in it names is asked as of who opens it
    DataBudget budget;
    if (resolve_book(held, [&](std::vector<u8>& page) {
            Scores::resolve(*this, page, source_of(pi), kNone, nullptr, nullptr, &budget);
        })) {
        dirty_[pi] |= kEquipDirty;
        tell_menu(pi);  // "containerMenu.broadcastChanges()": its client opens what it holds
    }
    send(pi, cb::OpenBook{hand});
}

// handleEditBook: what the screen of a book and quill says when it is closed - of the book in that slot of the hotbar, or in the
// off hand (Inventory.isHotbarSlot, 40): all of its pages, and a title if it was signed. (Of a slot with no such book, nothing.)
void Game::on_edit_book(u32 pi, const sb::EditBook& e) {
    if ((e.slot < 0 || e.slot >= static_cast<i32>(inv::kHotbarSize)) && e.slot != static_cast<i32>(inv::kOffhand)) return;
    Player& p = players_[pi];
    ItemStack& held = p.menu.inv.items[e.slot];
    if (held.empty() || item::effective(held, comp::kWritableBookContent).state != State::kSet) return;
    base::ByteBuf value;
    ItemStack book = held;
    bool written;
    if (!e.has_title) {
        // updateBookContents: WritableBookContent - each page as it is, and no filtered form of it
        put_count(value, e.pages);
        for (u32 i = 0; i < e.pages; ++i) put_string(value, e.page[i]), put_byte(value, 0);
        written = set_component(book, held.item(), comp::kWritableBookContent, value);
    } else {
        // signBook: "carried.transmuteCopy(Items.WRITTEN_BOOK)", without the pages of a book and quill, and with a
        // WrittenBookContent(title, player.getPlainTextName(), 0, pages, true), every page a Component.literal
        put_string(value, e.title), put_byte(value, 0);
        put_string(value, p.name);
        put_count(value, 0);
        put_count(value, e.pages);
        for (u32 i = 0; i < e.pages; ++i) {
            nbt::Writer w(value);
            w.root(nbt::kString), w.put_string(e.page[i]);
            put_byte(value, 0);
        }
        put_byte(value, 1);
        written = set_component(book, gen::item::kWrittenBook, comp::kWrittenBookContent, value, comp::kWritableBookContent);
    }
    // (What it is told back is what is in the slot now: the client has only its own copy of it changed. Heavier than a player may
    // carry - a hundred pages full of three-byte letters are three hundred kilobytes - it stays the book it was.)
    if (written && may_carry(p, book)) held = std::move(book);
    touch_inventory(pi);
}

}  // namespace server
