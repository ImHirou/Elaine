// SPDX-License-Identifier: GPL-3.0-or-later
// A compass that is bound to a lodestone.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   CompassItem (useOn, inventoryTick), LodestoneTracker.tick
//
// What it points at is a component of the stack (LODESTONE_TRACKER: a place in a dimension, and whether it is tracked), which its
// client reads. The server's part is that the place goes from it when there is no lodestone there any more - which it looks at
// with every tick that somebody carries it, in the place's own dimension alone: in any other nobody knows.
//
// Vanilla asks the points of interest, which are kept apart from the chunks and are there for any place at once. Here a place
// whose chunk is not in the world is looked at when that is: it is asked for once for each time somebody begins to carry
// such a compass (kLookEvery apart), and the needle finds its lodestone gone those few ticks later.
#include "item/codec.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace comp = item::component;
using State = item::Patches::State;

namespace {

// The stack with that LODESTONE_TRACKER, as `as`; an empty one, if there can be none (it always can).
ItemStack tracking(const ItemStack& stack, u32 count, std::span<const u8> tracker) {
    item::PatchBuilder patch(stack.patch());
    patch.set(comp::kLodestoneTracker, tracker);
    item::PatchId id = 0;
    if (patch.build(id) != item::Verdict::kOk) return {};
    return ItemStack(gen::item::kCompass, count, item::sanitized(gen::item::kCompass, id));
}

// Level.isInWorldBounds, but for the height: "x >= -30000000 && ... && x < 30000000"
constexpr i32 kWorldEdge = 30'000'000;
constexpr bool inside_edge(i32 v) { return v >= -kWorldEdge && v < kWorldEdge; }

}  // namespace

// CompassItem.useOn, of a lodestone that is clicked: the compass points at it from now on - the one in the hand if it is one
// alone and its holder is no creative player; else another, one less in the hand, that goes to the rest of what its holder has,
// or to the ground. Any other block: as with any item (kPass).
Game::Used Game::use_compass(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    const BlockPos pos = u.pos;
    if (world::block_of(world_.block(pos.x, pos.y, pos.z)) != world::block_of(gen::block::kLodestone)) return Used::kPass;
    if (!may_use(pi, held)) return Used::kFail;
    play_sound(gen::sound::kItemLodestoneCompassLock, cb::Sound::kSourcePlayers, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
               1.0f);
    // LodestoneTracker(Optional.of(GlobalPos.of(level.dimension(), pos)), true)
    const std::string_view dimension = kDimensions[dimension_].name;
    base::ByteBuf tracker;
    u8* p = tracker.reserve(2 + str_bound(dimension) + 8);
    p = put_bool(p, true);
    p = put_str(p, dimension);
    p = put_be64(p, pack_block_pos(pos.x, pos.y, pos.z));
    tracker.commit(put_bool(p, true));
    Player& pl = players_[pi];
    ItemStack& hand = u.hand == 0 ? pl.menu.inv.selected_item() : pl.menu.inv.items[inv::kOffhand];
    if (!pl.instabuild() && held.count() == 1) {
        hand = tracking(held, 1, {tracker.data, tracker.len});
    } else {
        ItemStack bound = tracking(held, 1, {tracker.data, tracker.len});
        consume(pi, u.hand);
        if (!pl.menu.inv.add(-1, bound, pl.instabuild())) drop(pi, std::move(bound), false, true);  // Prediction.PREDICTED
    }
    touch_inventory(pi);
    return Used::kSuccess;
}

// CompassItem.inventoryTick -> LodestoneTracker.tick, of a compass among what a player carries - asked in the walk over all of
// that which its maps are looked for in (Game::tick_maps): one that is tracked, and points to a place in this dimension, points
// nowhere (and is tracked still) where no lodestone is there. Nothing is kept or read but the component, and one block.
void Game::tick_compass(u32 pi, ItemStack& stack) {
    const item::Patches::Found found = item::patches().find(stack.patch(), comp::kLodestoneTracker);
    if (LIKELY(found.state != State::kSet)) return;
    Reader r(found.value);  // (LodestoneTracker.STREAM_CODEC, as t_lodestone_tracker writes it)
    if (r.u8v() == 0) return;
    const std::string_view dimension = r.str(32767);
    const BlockPos pos = unpack_block_pos(r.be64());
    if (r.u8v() == 0 || !r.ok || dimension != kDimensions[dimension_].name) return;
    // "level.isInWorldBounds(blockPos) && poiManager.existsAtPosition(PoiTypes.LODESTONE, blockPos)"
    if (pos.y >= world_.min_y() && pos.y <= world_.max_y() && inside_edge(pos.x) && inside_edge(pos.z)) {
        if (world_.find(pos.x >> 4, pos.z >> 4)) {
            if (LIKELY(world::block_of(world_.block(pos.x, pos.y, pos.z)) == world::block_of(gen::block::kLodestone))) return;
        } else {
            return look_for_lodestone(pi, stack.patch(), pos);
        }
    }
    static constexpr u8 kNowhere[] = {0, 1};  // LodestoneTracker(Optional.empty(), true)
    ItemStack lost = tracking(stack, stack.count(), kNowhere);
    if (lost.empty()) return;
    stack = std::move(lost);
    touch_inventory(pi);
}

// The chunk of a compass's place is not in the world: it is asked for, once for each such compass that somebody carries (it stays
// as long as any that nobody looks at), and one at a time - a client may write any number of places into its stacks.
void Game::look_for_lodestone(u32 pi, item::PatchId compass, BlockPos pos) {
    constexpr u64 kLookEvery = 20;
    Player& p = players_[pi];
    if (LIKELY(std::find(p.lodestones_sought.begin(), p.lodestones_sought.end(), compass) != p.lodestones_sought.end())) return;
    if (tick_ - p.lodestone_sought_at < kLookEvery) return;
    p.lodestone_sought_at = tick_;
    p.lodestones_sought.push_back(compass);
    world_.request(pos.x >> 4, pos.z >> 4);
}

// ...and one that is carried no more is asked for again when somebody takes it up: its lodestone may go while nobody looks.
void Game::forget_lodestones(Player& p) {
    std::erase_if(p.lodestones_sought, [&](item::PatchId compass) {
        return std::none_of(std::begin(p.menu.inv.items), std::end(p.menu.inv.items),
                            [&](const ItemStack& s) { return s.patch() == compass; });
    });
}

}  // namespace server
