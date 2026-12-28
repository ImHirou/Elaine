// SPDX-License-Identifier: GPL-3.0-or-later
// Hoppers, and what one container gives another. Ports of (26.3):
//   HopperBlock (getStateForPlacement, onPlace, neighborChanged, checkPoweredState, entityInside)
//   HopperBlockEntity (pushItemsTick, tryMoveItems, inventoryFull, ejectItems, getSlots, isFullContainer,
//   suckInItems, tryTakeInItemFromSlot, addItem (both), canPlaceItemInContainer, canTakeItemFromContainer,
//   tryMoveInItem, getContainerAt, getBlockContainer, getEntityContainer, canMergeItems, entityInside)
//   and of the containers it meets: BrewingStandBlockEntity (getSlotsForFace, canPlaceItem, canTakeItemThroughFace),
//   ChestBlock.getContainer (both halves of a pair, blocked or not),
//   AbstractFurnaceBlockEntity (getSlotsForFace, canPlaceItem, canPlaceItemThroughFace,
//   canTakeItemThroughFace, setItem)
//
// A hopper's five stacks, like a dropper's nine, are a Chest's (Game::chests_: one store for every
// block entity that is stacks and a menu); what a hopper has besides is its cooldown and the tick it
// last ran in. They tick in the order they were made, as vanilla's block entities do: a row of
// hoppers hands an item on by that order (HopperBlockEntity.tickedGameTime decides whether the
// next one waits eight ticks or seven).
//
// A cart with a hopper sucks as a hopper does (Game::Sucker), and where no block is a container an entity may be one: a cart, a
// boat that holds something (Game::holds_).
//
// The one container that is no block entity's is the composter's (WorldlyContainerHolder): what it takes and gives is with the
// rest of it, server/blocks/clicked.cpp (composter_takes, composter_gives).
#include "item/food.hpp"
#include "server/game.hpp"
#include "server/items/slots.hpp"
#include "server/redstone/redstone.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using namespace redstone;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

constexpr i32 kMoveItemSpeed = 8;  // HopperBlockEntity.MOVE_ITEM_SPEED
constexpr u32 kHopperSlots = 5, kDispenserSlots = 9;

// AbstractFurnaceBlockEntity.SLOTS_FOR_UP / DOWN / SIDES
constexpr u8 kFurnaceUp[] = {Furnace::kInput}, kFurnaceDown[] = {Furnace::kResult, Furnace::kFuel},
             kFurnaceSides[] = {Furnace::kFuel};
// BrewingStandBlockEntity.SLOTS_FOR_UP / DOWN / SIDES: the reagent from above; the bottles and the reagent out of
// its bottom; the bottles and the fuel through its sides.
constexpr u8 kBrewingUp[] = {3}, kBrewingDown[] = {0, 1, 2, 3}, kBrewingSides[] = {0, 1, 2, 4};

// HopperBlockEntity.canMergeItems
bool can_merge(const ItemStack& a, const ItemStack& b) {
    return a.count() <= a.max_stack() && item::same_item_same_components(a, b);
}

}  // namespace

// How many stacks the container of a block of this kind holds (Container.getContainerSize).
u32 Game::container_size(u32 kind) {
    return kind == block_kind::kDecoratedPot                                                                ? kPotSlots
           : kind == block_kind::kEnderChest                                                                ? 0
           : kind == block_kind::kBrewingStand                                                              ? kBrewingSlots
           : kind == block_kind::kLectern                                                                   ? kLecternSlots
           : kind == block_kind::kJukebox                                                                   ? kJukeboxSlots
           : kind == block_kind::kCampfire                                                                  ? kCampfireSlots
           : kind == block_kind::kChiseledBookshelf                                                         ? kBookshelfSlots
           : kind == block_kind::kShelf                                                                     ? kShelfSlots
           : kind == block_kind::kHopper                                                                    ? kHopperSlots
           : kind == block_kind::kDropper || kind == block_kind::kDispenser || kind == block_kind::kCrafter ? kDispenserSlots
                                                                                                            : Chest::kSlots;
}

// HopperBlockEntity.getBlockContainer: the container the block at `pos` is - a chest (both halves of a pair,
// the right one first: ChestBlock.getContainer(.., true)), a barrel, a hopper, a dropper, a dispenser, a furnace.
// Looking into one fills it, if it names a loot table (RandomizableContainerBlockEntity.unpackLootTable).
bool Game::container_at(BlockPos pos, ContainerView& out) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (!(st::kFlags[state] & st::kBlockEntity)) return false;
    const BlockInfo& info = world::block_info_of(state);
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    // (What is made may move all that `out` points to: it is looked for anew.)
    if (UNLIKELY(!ref)) return make_missing(pos) && container_at(pos, out);
    if (ref->data & kOpaqueBlockEntity) return false;
    out = {};
    out.kind = info.kind;
    out.pos[0] = pos;
    if (info.kind == block_kind::kFurnace) {
        out.furnace = &furnaces_[ref->data];
        out.count = 1, out.size = Furnace::kSlots;
        out.part[0] = out.furnace->items;
        return true;
    }
    if (!chest_kind(info.kind)) return false;
    // (An ender chest's block entity holds nothing, and a campfire's and a lectern's are no Container.)
    if (info.kind == block_kind::kEnderChest || info.kind == block_kind::kCampfire || info.kind == block_kind::kLectern)
        return false;
    const u32 own = ref->data;
    if (has_loot_table(own) && !unpack_loot(own)) return false;
    out.chest[0] = own;
    out.count = 1, out.size = container_size(info.kind);
    out.part[0] = chests_[own].items;
    if (info.kind == block_kind::kCrafter) out.crafter = &chests_[own];
    BlockPos other;
    if (info.kind == block_kind::kChest && chest_pair(state, pos, other)) {
        const world::BlockEntityRef* second = world_.block_entity(other.x, other.y, other.z);
        if (UNLIKELY(!second) && make_missing(other)) return container_at(pos, out);
        if (!second || (second->data & kOpaqueBlockEntity)) return true;
        const u32 its = second->data;
        if (has_loot_table(its) && !unpack_loot(its)) return true;
        // (DoubleBlockCombiner: the half whose `type` is right is the first.)
        const bool this_first = (state - info.first_state) / props::chest::kTypeStride % 3 == 2;
        const u32 a = this_first ? 0 : 1, b = 1 - a;
        out.chest[a] = own, out.pos[a] = pos, out.part[a] = chests_[own].items;
        out.chest[b] = its, out.pos[b] = other, out.part[b] = chests_[its].items;
        out.count = 2;
    }
    return true;
}

// HopperBlockEntity.getEntityContainer: of the entities in the block about (x, y, z) that hold something
// (CONTAINER_ENTITY_SELECTOR: alive, and a Container - a cart, a boat; a horse is none), one that is drawn. It is filled first,
// if it names a loot table (ContainerEntity: whoever asks for a stack unpacks it).
bool Game::entity_container_at(double x, double y, double z, ContainerView& out) {
    if (LIKELY(holds_.none())) return false;
    const world::Aabb box{{x - 0.5, y - 0.5, z - 0.5}, {x + 0.5, y + 0.5, z + 0.5}};
    std::vector<u32>& met = cart_scratch_;
    met.clear();
    const double reach = static_cast<double>(push_half_width_);
    push_grid_.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                        push_cell_of(box.max[2] + reach), [&](u32 slot) {
                            const u32 row = ents_.by_slot(slot);
                            if (entity::is_hull(ents_.type[row]) && holds_.find(slot) && world::intersects(box, box_of(row)))
                                met.push_back(slot);
                        });
    if (met.empty()) return false;
    const u32 slot = met[random_int(static_cast<u32>(met.size()))];
    unpack_hold(slot);
    Hold* const hold = holds_.find(slot);
    if (!hold) return false;
    out = {};
    out.hold = slot;
    out.count = 1, out.size = hold->size;
    out.part[0] = hold->items;
    return true;
}

// ComposterBlock.getContainer: no stacks, and its state as it is now.
[[gnu::noinline, gnu::cold]] bool Game::view_composter(BlockPos pos, BlockState state, ContainerView& out) {
    out = {};
    out.kind = block_kind::kComposter, out.pos[0] = pos, out.composter = state;
    return true;
}

// HopperBlockEntity.getContainerAt: what the block at `pos` is, or else an entity about (x, y, z).
bool Game::any_container_at(BlockPos pos, double x, double y, double z, ContainerView& out) {
    if (container_at(pos, out)) return true;
    // (A block that is a Container whose loot cannot be rolled here gives nothing, and hides who stands in it.)
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const u32 kind = world::block_info_of(state).kind;
    if (UNLIKELY(kind == block_kind::kComposter)) return view_composter(pos, state, out);
    const bool block = kind == block_kind::kFurnace || (chest_kind(kind) && kind != block_kind::kEnderChest &&
                                                        kind != block_kind::kCampfire && kind != block_kind::kLectern);
    if (UNLIKELY(block)) return out.hides = true, false;
    return entity_container_at(x, y, z, out);
}
bool Game::any_container_at(BlockPos pos, ContainerView& out) {
    return any_container_at(pos, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, out);
}

// Container.setChanged: its chunk is to be saved, and what reads it looks again.
void Game::container_view_changed(const ContainerView& c) {
    if (c.hold != kNone) return hold_changed(c.hold);
    for (u32 i = 0; i < c.count; ++i) {
        world_.mark_dirty(c.pos[i].x, c.pos[i].z);
        container_changed(c.pos[i]);
        if (UNLIKELY(c.kind == block_kind::kShelf)) game_event(events::kBlockActivate, c.pos[i]);  // ShelfBlockEntity.setChanged
    }
}

namespace {

// (Inlined, whatever else is written about it: a hopper with nothing to take asks this of each place over it, every tick.)
ALWAYS_INLINE ItemStack& slot_of(ContainerView& c, u32 slot) { return c.part[slot / c.size][slot % c.size]; }
u32 slot_count(const ContainerView& c) { return c.count * c.size; }
bool view_empty(ContainerView& c) {
    for (u32 i = 0; i < slot_count(c); ++i)
        if (!slot_of(c, i).empty()) return false;
    return true;
}
// HopperBlockEntity.getSlots: a WorldlyContainer's slots for the face - a furnace's, a brewing stand's. None: the
// container is no such, and gives all its slots to every face.
std::span<const u8> worldly_slots(const ContainerView& c, u32 face) {
    if (c.furnace)
        return face == world::kUp     ? std::span<const u8>(kFurnaceUp)
               : face == world::kDown ? std::span<const u8>(kFurnaceDown)
                                      : std::span<const u8>(kFurnaceSides);
    if (c.kind == block_kind::kBrewingStand)
        return face == world::kUp     ? std::span<const u8>(kBrewingUp)
               : face == world::kDown ? std::span<const u8>(kBrewingDown)
                                      : std::span<const u8>(kBrewingSides);
    return {};
}
// Container.canPlaceItem (and, of a furnace, canPlaceItemThroughFace, which is the same): a furnace takes nothing
// into its result, and into its fuel slot fuel alone - or an empty bucket, while none stands there.
bool can_place(ContainerView& c, u32 slot, const ItemStack& stack) {
    if (c.crafter) {
        // CrafterBlockEntity.canPlaceItem: not into a slot that is shut, nor onto a stack while a slot after it is
        // empty or holds less of the same - which spreads what comes in evenly over the grid.
        const Chest& crafter = *c.crafter;
        if (crafter.disabled >> slot & 1) return false;
        const ItemStack& in = crafter.items[slot];
        if (in.empty()) return true;
        if (in.count() >= in.max_stack()) return false;
        for (u32 i = slot + 1; i < 9; ++i) {  // smallerStackExist
            if (crafter.disabled >> i & 1) continue;
            const ItemStack& other = crafter.items[i];
            if (other.empty() || (other.count() < in.count() && same_item_same_components(other, in))) return false;
        }
        return true;
    }
    // ShulkerBoxBlockEntity.canPlaceItemThroughFace: no shulker box into a shulker box.
    if (c.kind == block_kind::kShulkerBox) return !item::is_shulker_box(stack.item());
    // ListBackedContainer.canPlaceItem, of a chiseled bookshelf: a book (acceptsItemType), into a slot that is empty
    // (it holds one: getMaxStackSize). JukeboxBlockEntity.canPlaceItem: a disc, into one that is empty.
    if (c.kind == block_kind::kChiseledBookshelf) return item::is_bookshelf_book(stack.item()) && c.part[0][slot].empty();
    if (c.kind == block_kind::kJukebox) {
        item::Song song;
        return item::song_of(stack, song) && c.part[0][slot].empty();
    }
    // BrewingStandBlockEntity.canPlaceItem: fuel into the fuel's slot, a reagent into the reagent's, and into a
    // bottle's place that is empty what a bottle's place takes.
    if (c.kind == block_kind::kBrewingStand)
        return slot == 4   ? item::is_brewing_fuel(stack)
               : slot == 3 ? item::brewing_reagent(stack)
                           : item::potion_input(stack) && c.part[0][slot].empty();
    if (!c.furnace) return true;
    if (slot == Furnace::kResult) return false;
    if (slot != Furnace::kFuel) return true;
    return item::is_fuel(stack) ||
           (stack.item() == proto::gen::item::kBucket && c.furnace->items[Furnace::kFuel].item() != proto::gen::item::kBucket);
}
}  // namespace

// Container.canPlaceItem, of the block alone: of a double chest the half that stands there. (A shulker box refuses another only
// through a face.)
bool Game::Slots::OfBlock::takes(i32 number, const ItemStack& stack) {
    u32 kind = 0, entry = 0;
    const std::span<ItemStack> all = stacks(kind, entry);
    if (number < 0 || static_cast<usize>(number) >= all.size()) return false;
    if (kind == block_kind::kShulkerBox) return true;
    ContainerView c;
    c.kind = kind, c.count = 1, c.size = static_cast<u32>(all.size()), c.part[0] = all.data();
    if (kind == block_kind::kFurnace)
        c.furnace = &g.furnaces_[entry];
    else if (kind == block_kind::kCrafter)
        c.crafter = &g.chests_[entry];
    return can_place(c, static_cast<u32>(number), stack);
}

namespace {

// WorldlyContainer.canTakeItemThroughFace: out of a furnace's bottom its fuel slot gives only what is in
// #furnace_fuel_bottom_takeable - buckets.
// Container.canTakeItem(into, ...), of the two that mind who takes: a jukebox gives its disc to what has an empty
// slot, a chiseled bookshelf a book to what has one - or a stack of the same that has room for it.
bool can_take(ContainerView& c, u32 slot, const ItemStack& stack, u32 face, const ItemStack* into, u32 into_slots) {
    if (c.kind == block_kind::kJukebox || c.kind == block_kind::kChiseledBookshelf) {
        for (u32 i = 0; i < into_slots; ++i) {
            if (into[i].empty()) return true;
            if (c.kind == block_kind::kChiseledBookshelf && same_item_same_components(stack, into[i]) &&
                into[i].count() + stack.count() <= std::min<u32>(99, into[i].max_stack()))
                return true;
        }
        return false;
    }
    // BrewingStandBlockEntity.canTakeItemThroughFace: out of the reagent's slot only a glass bottle.
    if (c.kind == block_kind::kBrewingStand) return slot != 3 || stack.item() == proto::gen::item::kGlassBottle;
    if (!c.furnace || face != world::kDown || slot != Furnace::kFuel) return true;
    return item::leaves_a_furnace(stack.item());
}

}  // namespace

// HopperBlockEntity.tryMoveInItem: `stack` into slot `slot` of the container - all of it into an empty slot,
// what fits onto the same thing. `from`: the hopper it comes out of (kNone: no hopper). True: something went in.
bool Game::try_move_in_item(u32 from_hopper, ContainerView& c, ItemStack& stack, u32 slot) {
    if (!can_place(c, slot, stack)) return false;
    ItemStack& current = slot_of(c, slot);
    const bool was_empty = view_empty(c);
    bool success = false;
    if (current.empty()) {
        if (c.furnace)
            c.furnace->set_item(slot, stack);  // (another input begins to cook from nothing)
        else if (c.kind == block_kind::kJukebox)
            jukebox_set_item(c.chest[0], stack);  // JukeboxBlockEntity.setTheItem: it plays
        else
            current = stack;
        stack = {};
        // ChiseledBookShelfBlockEntity.setItem: its state says the slot holds a book, and was the last touched.
        if (c.kind == block_kind::kChiseledBookshelf) bookshelf_slot_changed(c.pos[0], slot);
        success = true;
    } else if (can_merge(current, stack)) {
        const i32 space = static_cast<i32>(stack.max_stack()) - static_cast<i32>(current.count());
        const i32 count = std::min(static_cast<i32>(stack.count()), space);
        if (count > 0) {
            stack.shrink(static_cast<u32>(count));
            if (stack.empty()) stack = {};
            current.grow(static_cast<u32>(count));
            success = true;
        }
    }
    if (!success) return false;
    // A hopper that was empty waits before it passes on what it was given: eight ticks, or seven if it has had
    // its turn this tick and the giver's comes later.
    if (was_empty && c.kind == block_kind::kHopper) {
        Chest& hopper = chests_[c.chest[0]];
        if (!(hopper.timer > kMoveItemSpeed)) {
            const bool skip = from_hopper != kNone && hopper.ticked >= chests_[from_hopper].ticked;
            hopper.timer = kMoveItemSpeed - (skip ? 1 : 0);
        }
    }
    container_view_changed(c);
    return true;
}

// HopperBlockEntity.addItem(from, container, stack, direction): into the slots its face has, in their order.
// What is left of the stack stays in `stack`.
void Game::add_item_to_container(u32 from_hopper, ContainerView& c, ItemStack& stack, u32 face) {
    if (UNLIKELY(c.kind == block_kind::kComposter)) return composter_takes(c, stack, face);
    if (const std::span<const u8> slots = worldly_slots(c, face); !slots.empty() && face != kNoSide) {
        for (const u8 slot : slots) {
            if (stack.empty()) break;
            try_move_in_item(from_hopper, c, stack, slot);
        }
        return;
    }
    for (u32 i = 0; i < slot_count(c) && !stack.empty(); ++i) try_move_in_item(from_hopper, c, stack, i);
}

// ---------------------------------------------------------------------------- the hopper

// HopperBlockEntity.ejectItems: one item of its first stack that the container it points at takes.
bool Game::hopper_eject(u32 id, BlockPos pos, u32 facing) {
    ContainerView to;
    if (!any_container_at(step(pos, facing), to)) return false;
    const u32 face = world::opposite(facing);
    // isFullContainer: every slot of that face is a full stack
    bool full = true;
    if (const std::span<const u8> slots = worldly_slots(to, face); !slots.empty()) {
        for (const u8 slot : slots)
            full &= slot_of(to, slot).count() >= slot_of(to, slot).max_stack() && !slot_of(to, slot).empty();
    } else {
        for (u32 i = 0; i < slot_count(to) && full; ++i)
            full = !slot_of(to, i).empty() && slot_of(to, i).count() >= slot_of(to, i).max_stack();
    }
    if (full) return UNLIKELY(to.count == 0) && hopper_fill_composter(id, to, face);  // (a composter: no stacks)
    for (u32 slot = 0; slot < kHopperSlots; ++slot) {
        ItemStack& stack = chests_[id].items[slot];
        if (stack.empty()) continue;
        ItemStack one = stack.with_count(1);
        add_item_to_container(id, to, one, face);
        if (!one.empty()) continue;
        ItemStack& again = chests_[id].items[slot];
        again.shrink(1);
        if (again.empty()) again = {};
        container_view_changed(to);
        return true;
    }
    return false;
}

// The two of a composter, which has no stacks to go through: asked behind the loops that found nothing, and each by itself. (In
// the middle of the others they cost a hopper that waits, with no composter near, thirty instructions of 870: the compiler
// inlined less of what goes through the places over it.)
[[gnu::noinline, gnu::cold]] bool Game::hopper_fill_composter(u32 id, ContainerView& to, u32 face) {
    if (!composter_open(to, face)) return false;  // isFullContainer: it has no place there
    for (u32 slot = 0; slot < kHopperSlots; ++slot) {
        if (chests_[id].items[slot].empty()) continue;
        ItemStack one = chests_[id].items[slot].with_count(1);
        composter_takes(to, one, face);
        if (!one.empty()) continue;
        ItemStack& again = chests_[id].items[slot];
        again.shrink(1);
        if (again.empty()) again = {};
        return true;
    }
    return false;
}
[[gnu::noinline, gnu::cold]] bool Game::hopper_empty_composter(const Sucker& by, const ContainerView& from) {
    ItemStack meal;
    ContainerView self;
    if (!composter_gives(from, meal) || !sucker_view(by, self)) return false;
    if (by.cart != kNone) unpack_hold(by.cart);
    add_item_to_container(kNone, self, meal, kNoSide);
    return meal.empty();
}

// Who sucks, as a container. (By itself: it is asked once there is something to take, and in the midst of the loop over the places
// it costs whoever waits twenty instructions of 990.)
[[gnu::noinline]] bool Game::sucker_view(const Sucker& by, ContainerView& out) {
    if (by.cart == kNone) return container_at(by.pos, out);
    Hold* const hold = holds_.find(by.cart);
    if (!hold) return false;
    out = {};
    out.hold = by.cart;
    out.count = 1, out.size = hold->size;
    out.part[0] = hold->items;
    return true;
}

// HopperBlockEntity.suckInItems: one item out of the container over it - the first its bottom gives - or, with
// nothing in the way, an item that lies in or over its bowl. (Nothing is in the way of a cart's: "isGridAligned()" is false.)
bool Game::hopper_suck(const Sucker& by) {
    const BlockPos above{floor_int(by.x), floor_int(by.y + 1.0), floor_int(by.z)};
    ContainerView from;
    if (any_container_at(above, by.x, by.y + 1.0, by.z, from)) {
        // (Itself as a container only once there is something to take: an empty one over it is the usual case,
        // and what a hopper that waits costs every tick.)
        ContainerView self;
        bool have_self = false;
        const auto take = [&](u32 slot) {
            ItemStack& stack = slot_of(from, slot);
            if (stack.empty()) return false;
            if (!have_self) {
                if (!sucker_view(by, self)) return false;
                have_self = true;
            }
            if (!can_take(from, slot, stack, world::kDown, self.part[0], self.size)) return false;
            if (by.cart != kNone) unpack_hold(by.cart);  // (its own loot is rolled when one of its places is first asked for)
            ItemStack one = stack.with_count(1);
            add_item_to_container(kNone, self, one, kNoSide);
            if (!one.empty()) return false;
            ItemStack& again = slot_of(from, slot);
            again.shrink(1);
            if (again.empty()) again = {};
            // (Container.removeItem, of the two whose stack is seen: the shelf's state follows, the song ends.)
            if (from.kind == block_kind::kChiseledBookshelf) bookshelf_slot_changed(from.pos[0], slot);
            if (from.kind == block_kind::kJukebox) jukebox_set_item(from.chest[0], {});
            container_view_changed(from);
            return true;
        };
        if (const std::span<const u8> slots = worldly_slots(from, world::kDown); !slots.empty()) {
            for (const u8 slot : slots)
                if (take(slot)) return true;
            return false;
        }
        for (u32 i = 0; i < slot_count(from); ++i)
            if (take(i)) return true;
        return UNLIKELY(from.count == 0) && hopper_empty_composter(by, from);  // (a composter: no stacks)
    }
    // ("if (container == null)" is the only way to the items: what lies on a chest stays there, whatever is in that.)
    if (UNLIKELY(from.hides)) return false;
    if (by.cart == kNone && (st::kRedstone[world_.block(above.x, above.y, above.z)] & st::kBlocksHopper)) return false;
    // getItemsAtAndAbove: Hopper.SUCK_AABB, moved to where it is - from eleven sixteenths up its own block to the top of the
    // next.
    const double x = by.x - 0.5, y = by.y - 0.5, z = by.z - 0.5;
    return hopper_suck_items(by, {{x, y + 0.6875, z}, {x + 1.0, y + 2.0, z + 1.0}});
}

// ...the items in a box: the first of them all of which it takes in.
bool Game::hopper_suck_items(const Sucker& by, const world::Aabb& box) {
    const double half = static_cast<double>(entity_type::kInfo[entity_type::kItem].width / 2.0f);
    item_scratch_.clear();
    item_grid_.for_each(item_cell_of(box.min[0] - half), item_cell_of(box.min[2] - half), item_cell_of(box.max[0] + half),
                        item_cell_of(box.max[2] + half), [&](u32 slot) { item_scratch_.push_back(slot); });
    for (usize i = 0; i < item_scratch_.size(); ++i) {
        const u32 row = ents_.by_slot(item_scratch_[i]);
        if (row == kNone || !world::intersects(box_of(row), box)) continue;
        if (hopper_take_item_entity(by, item_scratch_[i])) return true;
    }
    return false;
}

// HopperBlockEntity.addItem(container, itemEntity): what fits of its stack; true only if all of it did.
bool Game::hopper_take_item_entity(const Sucker& by, u32 item_slot) {
    const u32 row = ents_.by_slot(item_slot);
    if (row == kNone || ents_.item[row].empty()) return false;
    ContainerView self;
    if (by.cart != kNone) unpack_hold(by.cart);
    if (!sucker_view(by, self)) return false;
    ItemStack rest = ents_.item[row];
    add_item_to_container(kNone, self, rest, kNoSide);
    if (rest.empty()) {
        remove_entity(item_slot);
        return true;
    }
    if (rest.count() != ents_.item[row].count()) {
        ents_.set_item(row, std::move(rest));
        wake(item_slot);
    }
    return false;
}

// HopperBlockEntity.tryMoveItems: out first, then in - and eight ticks of rest when either moved something.
bool Game::hopper_try_move(u32 id, BlockPos pos, bool suck, u32 item_slot) {
    if (chests_[id].timer > 0) return false;
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind != block_kind::kHopper || !hopper_enabled(state)) return false;
    bool changed = false;
    const auto empty = [&] {
        for (u32 i = 0; i < kHopperSlots; ++i)
            if (!chests_[id].items[i].empty()) return false;
        return true;
    };
    const auto full = [&] {  // inventoryFull
        for (u32 i = 0; i < kHopperSlots; ++i) {
            const ItemStack& s = chests_[id].items[i];
            if (s.empty() || s.count() != s.max_stack()) return false;
        }
        return true;
    };
    if (!empty()) changed = hopper_eject(id, pos, hopper_facing(state));
    if (!full()) {
        const Sucker self{kNone, pos, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5};  // getLevelX, getLevelY, getLevelZ
        changed |= suck ? hopper_suck(self) : hopper_take_item_entity(self, item_slot);
    }
    if (!changed) return false;
    chests_[id].timer = kMoveItemSpeed;
    world_.mark_dirty(pos.x, pos.z);
    container_changed(pos);
    return true;
}

// HopperBlockEntity.pushItemsTick, for every hopper, in the order they were made - and, between them, the ticks
// of the other block entities of chests_ that tick (tick_tickers), by when each was made.
void Game::tick_hoppers() {
    const usize n = hopper_order_.size();
    bool holes = false;
    for (usize i = 0; i < n; ++i) {
        const u32 id = hopper_order_[i];
        if (id == kNone) {
            holes = true;
            continue;
        }
        // (A jukebox, a campfire, a brewing stand that was made before this hopper has its tick before it: a
        // bottle a hopper gives a stand that is older than it is seen by the stand a tick later.)
        if (UNLIKELY(ticker_at_ < tickers_.size())) tick_tickers(chests_[id].made);
        Chest& h = chests_[id];
        const BlockPos pos{h.x, h.y, h.z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking || !in_border(pos))) continue;
        h.timer = java_sub(h.timer, 1);  // (a tag's TransferCooldown is any int, and that of the least comes to the largest)
        h.ticked = time_;
        if (h.timer > 0) continue;
        h.timer = 0;
        hopper_try_move(id, pos, true, kNone);
    }
    if (UNLIKELY(holes)) {
        usize kept = 0;
        for (const u32 id : hopper_order_)
            if (id != kNone) hopper_order_[kept++] = id;
        hopper_order_.resize(kept);
    }
    if (UNLIKELY(!tickers_.empty())) tick_tickers(~0u);  // (the ones made after the last hopper)
}

// HopperBlock.checkPoweredState: a signal holds it.
void Game::hopper_check_powered(BlockState state, BlockPos pos) {
    const bool on = !has_neighbour_signal(pos);
    if (on != hopper_enabled(state))
        set_block(pos, static_cast<BlockState>(on ? state - hop::kEnabledStride : state + hop::kEnabledStride), kUpdateClients);
}

// HopperBlock.entityInside: an item whose box reaches into its bowl is taken in.
void Game::hopper_entity_inside(u32 row, BlockPos pos) {
    if (ents_.type[row] != entity_type::kItem || ents_.item[row].empty()) return;
    const world::Aabb bowl{{static_cast<double>(pos.x), pos.y + 0.6875, static_cast<double>(pos.z)},
                           {pos.x + 1.0, pos.y + 2.0, pos.z + 1.0}};
    if (!world::intersects(box_of(row), bowl)) return;
    const world::BlockEntityRef* ref = block_entity_at(pos);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    hopper_try_move(ref->data, pos, false, ents_.slot[row]);
}

}  // namespace server
