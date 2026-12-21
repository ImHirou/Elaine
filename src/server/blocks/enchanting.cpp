// SPDX-License-Identifier: GPL-3.0-or-later
// The enchanting table: its menu, what it offers for the item that lies in it, and what taking an offer does.
//
// Vanilla's (26.3), read in the jar:
//   EnchantingTableBlock (useWithoutItem, getMenuProvider, BOOKSHELF_OFFSETS, isValidBookShelf),
//   EnchantingTableBlockEntity (saveAdditional, loadAdditional, applyImplicitComponents: its name, and no more),
//   EnchantmentMenu (slotsChanged, getEnchantmentList, clickMenuButton, quickMoveStack, removed),
//   EnchantmentHelper.getEnchantmentCost and selectEnchantment (server/items/loot.cpp), ItemStack.isEnchantable,
//   ItemStack.consume, Player.onEnchantmentPerformed and ServerPlayer's (lastSentExp), Player.enchantmentSeed
//   (XpSeed: 0 for a player that is new, drawn when a file that says 0 is read).
//
// The offers are drawn from a java.util.Random of the player's seed, and they are what a vanilla server offers bit
// for bit: a player whose seed is 0 - a new one - is offered the same by both, whatever the item and the
// bookshelves (container_probe -k enchanting), and the offers vanilla made for other seeds are held by a unit test
// (tests/unit/enchanting_test.cpp). What the seed becomes after an enchantment is the player's random source's,
// which no two servers share.
//
// Not here: the statistic and the advancement of an enchantment (Stats.ENCHANT_ITEM, ENCHANTED_ITEM); the book
// that turns over the table and the letters that fly to it are the client's.
#include "server/blocks/enchanting.hpp"

#include <algorithm>
#include <bitset>

#include "item/codec.hpp"
#include "item/components.hpp"
#include "server/commands/command.hpp"
#include "server/game.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace block_kind = proto::gen::block_kind;
namespace comp = item::component;

namespace enchanting {

namespace {

using State = item::Patches::State;

// BlockPos.betweenClosedStream(-2, 0, -2, 2, 1, 2).filter(|x| == 2 || |z| == 2): x fastest, then y, then z.
struct Places {
    Offset at[kShelfPlaces];
    constexpr Places() : at() {
        u32 n = 0;
        for (i32 z = -2; z <= 2; ++z)
            for (i32 y = 0; y <= 1; ++y)
                for (i32 x = -2; x <= 2; ++x)
                    if (x == 2 || x == -2 || z == 2 || z == -2)
                        at[n++] = {static_cast<i8>(x), static_cast<i8>(y), static_cast<i8>(z)};
    }
};
constexpr Places kPlaces;

i32 next_int(void* r, i32 bound) { return static_cast<worldgen::LegacyRandom*>(r)->next_int(bound); }
float next_float(void* r) { return static_cast<worldgen::LegacyRandom*>(r)->next_float(); }

// The seed of an option: "enchantmentSeed.get() + slot" - an int's sum, then setSeed's long.
i64 option_seed(i32 seed, u32 slot) { return static_cast<i32>(static_cast<u32>(seed) + slot); }

// getEnchantmentList, on a random source the caller goes on drawing from (the clue is drawn after it).
u32 list_of(worldgen::LegacyRandom& r, const item::ItemStack& item, i32 seed, u32 slot, i32 cost, loot::Chosen* out) {
    r.set_seed(option_seed(seed, slot));
    const loot::Draws draws{&r, &next_int, &next_float};
    u32 n = loot::select_enchantments(draws, item.item(), enchantable_value(item), cost, gen::loot::kInEnchantingTable, out);
    // "if (itemStack.is(Items.BOOK) && list.size() > 1) list.remove(random.nextInt(list.size()))"
    if (item.item() == gen::item::kBook && n > 1) {
        const u32 gone = static_cast<u32>(r.next_int(static_cast<i32>(n)));
        std::copy(out + gone + 1, out + n, out + gone);
        --n;
    }
    return n;
}

}  // namespace

const Offset* shelf_places() { return kPlaces.at; }

u32 enchantable_value(const item::ItemStack& s) {
    if (s.empty()) return 0;
    const item::Patches::Found found = item::effective(s, comp::kEnchantable);
    if (found.state != State::kSet || found.value.empty()) return 0;
    u32 v = 0;
    get_varint_slow(found.value.data(), found.value.data() + found.value.size(), v);
    return v;
}

bool is_enchantable(const item::ItemStack& s) {
    if (s.empty() || item::effective(s, comp::kEnchantable).state != State::kSet) return false;
    const item::Patches::Found enchantments = item::effective(s, comp::kEnchantments);
    return enchantments.state == State::kSet && !enchantments.value.empty() && enchantments.value[0] == 0;  // a list of none
}

void offers(const item::ItemStack& item, i32 seed, u32 shelves, i32* numbers) {
    for (u32 i = 0; i < 3; ++i) numbers[kCost + i] = 0, numbers[kClue + i] = -1, numbers[kClueLevel + i] = -1;
    if (item.empty() || !is_enchantable(item)) return;
    worldgen::LegacyRandom r(seed);
    const u32 value = enchantable_value(item);
    const u32 books = std::min<u32>(shelves, 15);
    for (u32 i = 0; i < 3; ++i) {
        // EnchantmentHelper.getEnchantmentCost: nothing (and no draw) of a stack that is not ENCHANTABLE
        i32 cost = 0;
        if (value != 0) {
            const i32 selected = r.next_int(8) + 1 + static_cast<i32>(books >> 1) + r.next_int(static_cast<i32>(books) + 1);
            cost = i == 0   ? std::max(selected / 3, 1)
                   : i == 1 ? selected * 2 / 3 + 1
                            : std::max(selected, static_cast<i32>(books) * 2);
        }
        numbers[kCost + i] = cost < static_cast<i32>(i) + 1 ? 0 : cost;
    }
    loot::Chosen list[loot::kMostChosen];
    for (u32 i = 0; i < 3; ++i) {
        if (numbers[kCost + i] <= 0) continue;
        const u32 n = list_of(r, item, seed, i, numbers[kCost + i], list);
        if (n == 0) continue;
        const loot::Chosen& shown = list[r.next_int(static_cast<i32>(n))];
        numbers[kClue + i] = shown.enchantment;  // (the registry's id: holders.getId)
        numbers[kClueLevel + i] = shown.level;
    }
}

u32 enchantments_for(const item::ItemStack& item, i32 seed, u32 slot, i32 cost, loot::Chosen* out) {
    worldgen::LegacyRandom r(seed);
    return list_of(r, item, seed, slot, cost, out);
}

}  // namespace enchanting

// ---------------------------------------------------------------------------- the block

namespace {

// BlockTags.ENCHANTMENT_POWER_PROVIDER and ENCHANTMENT_POWER_TRANSMITTER, by block: what the jar's tags hold, read
// once (cmd::tag_members) - a block is in a tag for all of its states.
struct ShelfTags {
    std::bitset<gen::state::kBlockCount> provider, transmitter;
    ShelfTags() {
        std::vector<u16> members;
        if (cmd::tag_members("minecraft:block", "minecraft:enchantment_power_provider", members))
            for (const u16 b : members) provider.set(b);
        members.clear();
        if (cmd::tag_members("minecraft:block", "minecraft:enchantment_power_transmitter", members))
            for (const u16 b : members) transmitter.set(b);
    }
};
const ShelfTags& shelf_tags() {
    static const ShelfTags tags;
    return tags;
}

// A text component that is kept as an entry of a tag, as a tag of its own (type, payload): a menu's title.
std::span<const u8> nameless(nbt::Tag entry, base::ByteBuf& scratch) {
    scratch.clear();
    *scratch.reserve(1) = entry.type;
    ++scratch.len;
    scratch.append(entry.bytes().data(), entry.bytes().size());
    return {scratch.data, scratch.len};
}

}  // namespace

// EnchantmentMenu.slotsChanged, of the bookshelves: each place around the table where one stands with nothing but
// what lets its power through (air, mostly) between it and the table (EnchantingTableBlock.isValidBookShelf).
u32 Game::enchanting_shelves(BlockPos pos) const {
    const ShelfTags& tags = shelf_tags();
    const enchanting::Offset* places = enchanting::shelf_places();
    u32 n = 0;
    for (u32 i = 0; i < enchanting::kShelfPlaces; ++i) {
        const enchanting::Offset o = places[i];
        if (!tags.provider[world::block_of(world_.block(pos.x + o.x, pos.y + o.y, pos.z + o.z))]) continue;
        if (!tags.transmitter[world::block_of(world_.block(pos.x + o.x / 2, pos.y + o.y, pos.z + o.z / 2))]) continue;
        ++n;
    }
    return n;
}

// EnchantingTableBlock.useWithoutItem: "player.openMenu(state.getMenuProvider(level, pos))" - a menu of the
// player's own, named as the table is (container.enchant), its seed the player's.
Game::Used Game::use_enchanting_table(u32 pi, BlockPos pos, u32 hand) {
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    // (getMenuProvider: null without its block entity - openMenu of null opens nothing)
    if (!ref || (ref->data & kOpaqueBlockEntity)) return Used::kSuccess;
    nbt::Doc kept;
    base::ByteBuf named;
    const nbt::Tag name = kept_entry(gadgets_[ref->data].keep, "CustomName", kept);
    const std::span<const u8> title = name ? nameless(name, named) : std::span<const u8>(title_enchanting_);
    open_menu(pi, Menu::Kind::kEnchantment, gen::menu::kEnchantment, title, 0);
    Player& p = players_[pi];
    p.open_pos = pos;
    p.menu.open_enchantment(p.enchant_seed);
    p.menu.send_all(out(pi), p.threshold, containers(p));
    return Used::kSuccess;
}

// BlockEntity.applyComponents of an enchanting table: its name is the stack's (applyImplicitComponents), and the
// rest of the stack's patch are its components.
void Game::enchanting_table_from_stack(BlockPos pos, const ItemStack& stack) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    Gadget& g = gadgets_[ref->data];
    base::ByteBuf rest, map;
    nbt::Writer w(rest), mw(map);
    w.root(nbt::kCompound);
    u32 entries = 0, components = 0;
    if (const item::Patches::Found name = item::effective(stack, comp::kCustomName); name.state == item::Patches::State::kSet) {
        w.put_raw("CustomName", static_cast<nbt::Type>(name.value[0]), name.value.subspan(1));
        ++entries;
    }
    if (stack.patch()) {
        for (const item::Patches::Entry& e : item::patches().entries(stack.patch())) {
            const bool taken = e.type == comp::kBlockEntityData || e.type == comp::kBlockState || e.type == comp::kCustomName;
            if (e.removed || taken || item::transient(e.type)) continue;
            item::value_to_nbt(e.type, item::patches().wire(stack.patch()).subspan(e.off, e.len), mw,
                               item::component_name(e.type));
            ++components;
        }
    }
    if (components) {
        mw.end_compound();
        w.put_raw("components", nbt::kCompound, {map.data, map.len});
    }
    w.end_compound();
    drop_kept(g.keep);
    if (entries + components) g.keep = keep_tag({rest.data, rest.len});
    world_.mark_dirty(pos.x, pos.z);
}

// ---------------------------------------------------------------------------- the button

// EnchantmentMenu.clickMenuButton, then handleContainerButtonClick's broadcastChanges. Each setItem of the menu's
// container runs slotsChanged, whose broadcastChanges is only in its branch of an item that may be enchanted - and the
// item is one that may not, from the moment it was enchanted (or became an enchanted book): what changed goes out
// once, behind the sound.
void Game::enchant_button(u32 pi, i32 id) {
    Player& p = players_[pi];
    Menu& m = p.menu;
    if (id < 0 || id >= 3) return;  // ("Util.logAndPauseIfInIde": nothing is done, nothing told)
    const bool infinite = p.instabuild();
    ItemStack& lapis = m.enchant_slot(1);
    const i32 need = id + 1;  // "enchantmentCost": levels and lapis
    if ((lapis.empty() || static_cast<i32>(lapis.count()) < need) && !infinite) return;
    i32* numbers = m.enchant_numbers();
    const i32 cost = numbers[enchanting::kCost + id];
    if (cost <= 0 || m.enchant_slot(0).empty() || ((p.xp.level < need || p.xp.level < cost) && !infinite)) return;
    const Menu::Ctx cx = menu_ctx(pi);
    loot::Chosen chosen[loot::kMostChosen];
    const u32 n = enchanting::enchantments_for(m.enchant_slot(0), numbers[enchanting::kSeed], static_cast<u32>(id), cost, chosen);
    if (n != 0) {
        // Player.onEnchantmentPerformed: the levels, and a seed of its random source's - which the menu learns later
        p.xp.level -= need;
        if (p.xp.level < 0) p.xp.level = 0, p.xp.progress = 0, p.xp.total = 0;
        p.enchant_seed = static_cast<i32>(static_cast<u32>(random()));
        p.sent_xp = Player::kXpUnsent;  // ServerPlayer: "lastSentExp = -1"
        if (m.enchant_slot(0).item() == gen::item::kBook) {
            // "itemStack.transmuteCopy(Items.ENCHANTED_BOOK)": the same stack of another item, into the slot
            const ItemStack book = m.enchant_slot(0);
            item::PatchId patch = book.patch();
            if (patch) item::patches().retain(patch);
            patch = item::sanitized(gen::item::kEnchantedBook, patch);
            m.set_enchant_slot(0, ItemStack(gen::item::kEnchantedBook, book.count(), patch), cx);
        }
        ItemStack enchanted = m.enchant_slot(0);
        for (u32 k = 0; k < n; ++k) loot::enchant_stack(enchanted, chosen[k].enchantment, chosen[k].level);
        m.enchant_slot(0) = std::move(enchanted);             // (the stack itself changes: no setItem)
        if (!infinite) lapis.shrink(static_cast<u32>(need));  // ItemStack.consume
        if (lapis.empty()) m.set_enchant_slot(1, {}, cx);
        m.enchant_changed(cx);  // "enchantSlots.setChanged()"
        numbers[enchanting::kSeed] = p.enchant_seed;
        m.enchant_changed(cx);
        const BlockPos pos = p.open_pos;
        play_sound(gen::sound::kBlockEnchantmentTableUse, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
                   random_float() * 0.1f + 0.9f);
    }
    apply_effects(pi);
    m.send_changes(out(pi), p.threshold, containers(p));
}

}  // namespace server
