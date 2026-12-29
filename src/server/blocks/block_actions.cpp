// SPDX-License-Identifier: GPL-3.0-or-later
// What a (creative) player can do to blocks, and how the result reaches everyone who sees it.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   ServerGamePacketListenerImpl.handlePlayerAction / handleUseItemOn / handleUseItem /
//     handlePickItemFromBlock / handlePickItemFromEntity / tryPickItem
//   ServerPlayerGameMode.handleBlockBreakAction / destroyBlock / useItemOn / useItem
//   BlockItem.place, BlockPlaceContext, CollisionGetter.isUnobstructed
//   ChunkHolder.broadcastChanges, ServerGamePacketListenerImpl.tick (the acknowledgement)
//
// What is NOT here yet, and deliberately has no stand-in: block behaviour beyond storing a state.
// A block is placeable only if every hook vanilla would run for it is implemented (the generated
// BlockInfo::flags placement kind, see tools/mcgen/gen.py placement_kind), so the world never holds
// a block whose reaction to being clicked, updated or broken we would have to invent.
#include <cmath>
#include <utility>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "item/combat.hpp"
#include "item/using.hpp"
#include "phys/mth.hpp"
#include "server/game.hpp"
#include "server/items/loot_level.hpp"
#include "server/records/criteria.hpp"
#include "server/viewers.hpp"
#include "world/block_sounds.hpp"
#include "world/chunk_codec.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_flag = world::block_flag;
namespace item_flag = world::item_flag;

namespace {

// Attributes.BLOCK_INTERACTION_RANGE is 4.5; ServerPlayer adds 0.5 in creative (Game::block_reach).
// The server then checks with some slack (isWithinBlockInteractionRange(pos, buffer)): one block
// for a click, four for a menu that is open on a block.
// handleUseItemOn: how far from the centre of the clicked block the hit location may be, per axis.
constexpr double kHitLimit = 1.0000001;
// Shapes.joinIsNotEmpty merges coordinates closer than this: thinner overlaps do not count.
constexpr double kShapeEpsilon = 1.0e-7;

// Direction.getAxis() as an index into BlockInfo::alt for kPlaceAxis (x, y, z).
constexpr u32 kAxisOf[6] = {1, 1, 2, 2, 0, 0};

// The blocks whose class has a useItemOn and no useWithoutItem: a click that one of them takes is the item's, with whatever is
// in the hand, nothing too. (Those that have both say which it was: Game::of_item.)
bool only_takes_items(u32 kind) {
    namespace k = gen::block_kind;
    switch (kind) {
        case k::kCauldron:
        case k::kBeehive:
        case k::kCampfire:
        case k::kCandle:
        case k::kGolemStatue:
        case k::kPumpkin:
        case k::kRedstoneOre:
        case k::kShelf:
        case k::kTnt:
        case k::kVault: return true;
        default: return false;
    }
}

}  // namespace

// ---------------------------------------------------------------------------- helpers

// Player.isWithinBlockInteractionRange: distance from the eyes - where its pose has them (getEyePosition) - to the
// block's unit cube.
bool Game::within_reach(u32 pi, BlockPos pos, double buffer) const {
    const double ex = ents_.x[pi], ey = eye_y(pi), ez = ents_.z[pi];
    const double dx = std::max(std::max(pos.x - ex, ex - (pos.x + 1.0)), 0.0);
    const double dy = std::max(std::max(pos.y - ey, ey - (pos.y + 1.0)), 0.0);
    const double dz = std::max(std::max(pos.z - ez, ez - (pos.z + 1.0)), 0.0);
    const double reach = block_reach(pi) + buffer;
    return dx * dx + dy * dy + dz * dz < reach * reach;
}

// Direction.fromYRot: the horizontal direction a yaw looks in (Entity.getDirection).
u32 Game::horizontal_direction(float yaw) {
    static constexpr u32 k2d[4] = {world::kSouth, world::kWest, world::kNorth, world::kEast};  // Direction.from2DDataValue
    return k2d[floor_int(static_cast<double>(yaw) / 90.0 + 0.5) & 3];
}

// Level.getBlockState as a packet needs it: void air outside the build height.
BlockState Game::state_for_client(BlockPos pos) const {
    if (pos.y < world_.min_y() || pos.y > world_.max_y()) return static_cast<BlockState>(gen::block::kVoidAir);
    return world_.block(pos.x, pos.y, pos.z);
}

// BlockEntity.getUpdatePacket of the one that is there: what it shows its viewers, of those that show something (a sign its
// text). (A block on its way has a tag for the chunk's packet - getUpdateTag - and no packet of its own:
// PistonMovingBlockEntity.getUpdatePacket is BlockEntity's, null.)
bool Game::block_entity_shows(BlockPos pos, cb::BlockEntityData& out) const {
    const std::span<const u8> tag = world_.block_entity_tag(pos.x, pos.y, pos.z);
    if (tag.empty()) return false;
    const u32 type = world_.block_entity(pos.x, pos.y, pos.z)->type;
    out = {pos.x, pos.y, pos.z, type, tag};
    return type != gen::block_entity_type::kPiston;
}

// Level.getEntities(null, box): every entity whose box meets `box` - what lies, flies, stands, hangs or is dying - but who
// watches (NO_SPECTATORS), as rows, in no order that anybody asks about. (`spectators`: they too - a selector finds them.)
void Game::entities_in(const world::Aabb& box, std::vector<u32>& rows, bool spectators) const {
    rows.clear();
    const u32 np = static_cast<u32>(players_.size());
    const auto add = [&](u32 slot) {
        const u32 row = ents_.by_slot(slot);
        if (row < np && !spectators && players_[row].spectator()) return;
        if (in_search(row, box) && world::intersects(box_of(row), box)) rows.push_back(row);
    };
    const auto of_pushed = [&](const PushGrid& grid, float half_width) {
        const double reach = static_cast<double>(half_width);
        grid.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                      push_cell_of(box.max[2] + reach), add);
    };
    of_pushed(push_grid_, push_half_width_);
    if (still_grid_.size() != 0) of_pushed(still_grid_, still_half_width_);
    const auto of_lying = [&](const ItemGrid& grid, u32 type) {
        const double reach = static_cast<double>(entity_type::kInfo[type].width / 2.0f);
        grid.for_each(item_cell_of(box.min[0] - reach), item_cell_of(box.min[2] - reach), item_cell_of(box.max[0] + reach),
                      item_cell_of(box.max[2] + reach), add);
    };
    of_lying(item_grid_, entity_type::kItem);
    if (orb_count_ != 0) of_lying(orb_grid_, entity_type::kExperienceOrb);
    for (const std::vector<u32>* slots : {&tnt_, &falling_slots_, &shot_slots_})
        for (const u32 slot : *slots) add(slot);
    for (const Cloud& c : clouds_) add(c.slot);
    for (const ItemSpawner& s : item_spawners_) add(s.slot);
}

// EntityGetter.isUnobstructed(source, shape), inverted: is somebody who blocks building (Entity.blocksBuilding) where one
// of the boxes at `origin` is? That is what lives - one that is dying as well, an armor stand -, a boat, a minecart, an end
// crystal, primed TNT and a block that fell of itself; no item, no orb, nothing that flies or hangs on a wall, and no
// spectator (getEntities: NO_SPECTATORS). Nobody is excepted: a player is in the way of the block it places itself.
bool Game::anybody_in(std::span<const world::Box> boxes, const double origin[3], u32* looked) const {
    if (boxes.empty()) return false;
    // "getEntities(source, shape.bounds())": the cells to look in.
    double lo[2], hi[2], top = boxes[0].max[1], bottom = boxes[0].min[1];
    for (u32 i = 0; i < 2; ++i) {
        const u32 a = i * 2;  // x, z
        lo[i] = boxes[0].min[a], hi[i] = boxes[0].max[a];
        for (const world::Box& b : boxes) lo[i] = std::min(lo[i], b.min[a]), hi[i] = std::max(hi[i], b.max[a]);
        lo[i] += origin[a], hi[i] += origin[a];
    }
    for (const world::Box& b : boxes) top = std::max(top, b.max[1]), bottom = std::min(bottom, b.min[1]);
    top += origin[1], bottom += origin[1];
    const world::Aabb searched{{lo[0], bottom, lo[1]}, {hi[0], top, hi[1]}};
    // "Shapes.joinIsNotEmpty(shape, Shapes.create(entity.getBoundingBox()), BooleanOp.AND)"
    const auto in_the_way = [&](u32 row) {
        if (out_of_search(ents_.y[row], top) || out_of_sections(row, searched)) return false;
        const world::Aabb box = box_of(row);
        for (const world::Box& b : boxes) {
            bool overlap = true;
            for (u32 a = 0; a < 3; ++a)
                overlap &=
                    std::min(box.max[a], origin[a] + b.max[a]) - std::max(box.min[a], origin[a] + b.min[a]) > kShapeEpsilon;
            if (overlap) return true;
        }
        return false;
    };
    const u32 np = static_cast<u32>(players_.size());
    bool found = false;
    u32 seen = static_cast<u32>(tnt_.size() + falling_slots_.size());
    const auto in_grid = [&](const PushGrid& grid, float half_width) {
        const double reach = static_cast<double>(half_width);
        grid.for_each(push_cell_of(lo[0] - reach), push_cell_of(lo[1] - reach), push_cell_of(hi[0] + reach),
                      push_cell_of(hi[1] + reach), [&](u32 slot) {
                          ++seen;
                          const u32 row = ents_.by_slot(slot);
                          if (row < np ? players_[row].spectator() : !entity_type::kInfo[ents_.type[row]].blocks_building) return;
                          found = found || in_the_way(row);
                      });
    };
    in_grid(push_grid_, push_half_width_);
    if (still_grid_.size() != 0) in_grid(still_grid_, still_half_width_);
    for (const u32 slot : tnt_) found = found || in_the_way(ents_.by_slot(slot));
    for (const u32 slot : falling_slots_) found = found || (falling_[slot].blocks_building && in_the_way(ents_.by_slot(slot)));
    if (looked) *looked += seen;
    return found;
}

// CollisionGetter.isUnobstructed(state, pos, context), inverted: is somebody where this state's collision shape would be at
// `pos`? That state's alone: nobody asks about the upper half of a door, or the head of a bed. (Powder snow has no shape to
// who places it - "context.isPlacement()" - and none here; a shulker box that is not there yet is a whole block.)
bool Game::obstructed(BlockState s, BlockPos pos) const {
    bool dynamic = false;
    std::span<const world::Box> boxes = world::collision_boxes(s, dynamic);
    double origin[3] = {static_cast<double>(pos.x), static_cast<double>(pos.y), static_cast<double>(pos.z)};
    // Bamboo, a speleothem: one box, where BlockState.getOffset puts it in its block.
    world::Box moved_box;
    if (const double* b = dynamic ? world::moved_collision_box(s) : nullptr) {
        double off[3];
        world::outline_offset(s, pos.x, pos.z, off);
        for (int a = 0; a < 3; ++a) origin[a] += off[a];
        moved_box = {{b[0], b[2], b[4]}, {b[1], b[3], b[5]}};
        boxes = {&moved_box, 1};
    }
    return anybody_in(boxes, origin);
}

// ChunkMap.getPlayers(pos, borderOnly): viewers_ gets the players that track the chunk - it is in
// their view and has been sent - and, when asked for, border_ those of them for whom one of the
// eight chunks around it is not tracked (isChunkOnTrackedBorder).
void Game::find_viewers(i32 cx, i32 cz, bool want_border) {
    viewers_.clear();
    border_.clear();
    find_in_view(pcx_.data(), pcz_.data(), pview_.data(), static_cast<u32>(players_.size()), cx, cz, kViewMargin, viewers_);
    usize kept = 0;
    for (const u32 pi : viewers_) {
        if (UNLIKELY(senders_[pi].pending != 0) && senders_[pi].test(cx, cz)) continue;
        viewers_[kept++] = pi;
        if (!want_border) continue;
        bool border = false;
        for (i32 dz = -1; dz <= 1 && !border; ++dz)
            for (i32 dx = -1; dx <= 1 && !border; ++dx) border = (dx || dz) && !chunk_tracked(pi, cx + dx, cz + dz);
        if (border) border_.push_back(pi);
    }
    viewers_.resize(kept);
}

// ---------------------------------------------------------------------------- breaking

// handlePlayerAction. What becomes of a block that is being broken is server/blocks/mining.cpp's.
void Game::on_player_action(u32 pi, const sb::PlayerAction& a) {
    using A = sb::PlayerAction;
    if (!client_loaded(players_[pi])) return;
    acted(pi);
    // (A spectator's drops, swaps and stabs are passed over.)
    if (players_[pi].spectator() && a.action != A::kStartDestroyBlock && a.action != A::kAbortDestroyBlock &&
        a.action != A::kStopDestroyBlock && a.action != A::kChangeDestroyDirection)
        return;
    switch (a.action) {
        case A::kDropItem: return on_drop_key(pi, false);
        case A::kDropAllItems: return on_drop_key(pi, true);
        case A::kSwapItemWithOffhand: return on_swap_hands(pi);
        // "player.releaseUsingItem()": what is eaten is let go of (ItemStack.releaseUsing does nothing of it) -
        // and a bow shoots.
        case A::kReleaseUseItem: return release_using(pi);
        // Player.cancelUsingItem (26.4): "stopUsingItem()" - it is put down, and nothing comes of it.
        case A::kCancelUseItem: return stop_using(pi);
        // The attack of a spear: "if (!player.cannotAttackWithItem(mainHand, 5)) PIERCING_WEAPON.attack(player, MAINHAND)".
        case A::kStab: return piercing_attack(pi);
        default: break;  // the four that are about breaking a block
    }
    handle_block_break_action(pi, a);
    // ackBlockChangesUpTo: whatever came of it. What the server did not confirm with a block of
    // its own, the client takes back when the ack arrives.
    if (UNLIKELY(a.sequence < 0)) return kick_failed(pi);  // "Expected packet sequence nr >= 0"
    ack(pi, a.sequence);
}

// ---------------------------------------------------------------------------- placing

// ServerPlayer.sendBuildLimitMessage: over the hotbar, in red, how high one may build, or how low.
void Game::build_limit_message(u32 pi, bool too_high) {
    text::Text said = text::Text::translatable(too_high ? "build.tooHigh" : "build.tooLow");
    said.arg(too_high ? world_.max_y() : world_.min_y()).color(text::Color::kRed);
    system_message(pi, said, true);
}

// handleUseItemOn + ServerPlayerGameMode.useItemOn
void Game::on_use_item_on(u32 pi, const sb::UseItemOn& u) {
    Player& p = players_[pi];
    if (!client_loaded(p)) return;
    if (UNLIKELY(u.sequence < 0)) return kick_failed(pi);  // ackBlockChangesUpTo: "Expected packet sequence nr >= 0"
    ack(pi, u.sequence);
    const BlockPos pos = u.pos;
    if (!within_reach(pi, pos)) return;
    // The hit location has to be on (or within rounding of) the block it names. Written as vanilla
    // writes it, so that a NaN passes here exactly as it does there.
    const double hx = (static_cast<double>(pos.x) + static_cast<double>(u.cursor_x)) - (static_cast<double>(pos.x) + 0.5);
    const double hy = (static_cast<double>(pos.y) + static_cast<double>(u.cursor_y)) - (static_cast<double>(pos.y) + 0.5);
    const double hz = (static_cast<double>(pos.z) + static_cast<double>(u.cursor_z)) - (static_cast<double>(pos.z) + 0.5);
    if (std::fabs(hx) >= kHitLimit || std::fabs(hy) >= kHitLimit || std::fabs(hz) >= kHitLimit) return;
    acted(pi);
    if (pos.y > world_.max_y() || pos.y < world_.min_y()) return build_limit_message(pi, pos.y > world_.max_y());

    if (UNLIKELY(p.awaiting_teleport || !may_interact(pos))) {
        // (The one thing handleUseItemOn has to say of any click it passes over, wherever that was.)
        build_limit_message(pi, true);
    } else {
        const Inventory& inv = p.menu.inv;
        // A copy: a block that opens a menu puts what the old menu held back into the inventory.
        const ItemStack held = u.hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
        const bool hands_full = !inv.selected_item().empty() || !inv.items[inv::kOffhand].empty();
        // The clicked block gets the click first unless the player sneaks with something in hand
        // (ServerPlayerGameMode.useItemOn: useItemOn, then - main hand - useWithoutItem) - which a spectator is not asked.
        const BlockState clicked = world_.block(pos.x, pos.y, pos.z);
        const world::BlockInfo& block = world::block_info_of(clicked);
        const bool takes_click = (!(p.shift && hands_full) || p.spectator()) && (block.flags & block_flag::kInteractive);
        // A block with a use hook that nobody has ported cannot be placed; where a world that was
        // imported holds one, doing nothing is the only answer that does not invent behaviour.
        // The same for a block entity that is kept as the tag it came with: a chest whose
        // contents this server does not read is not opened as if it were empty.
        // (Whatever is done with the block or a stack on it from here on finds the block entity there: block_entity_at.)
        const world::BlockEntityRef* be = block.block_entity != gen::kNoBlockEntity ? block_entity_at(pos) : nullptr;
        // (Nor is one that is asked for its name and its lock too often, where those are heavy: each click reads them.)
        const bool unknown = takes_click && (block.kind == gen::block_kind::kPlain || (be && (be->data & kOpaqueBlockEntity)) ||
                                             (be && !admit_copy(p, kept_bytes(*be, block.kind))));
        // InteractionResult.SUCCESS - of the block, or of BlockItem.place: the arm swings. The
        // client predicted it for itself; the others see the hand's interact animation, the stack's as it was before. Vanilla
        // runs the swing twice here - the same branch stands twice in handleUseItemOn - and so sends two packets; the second
        // begins the same swing again in the same tick, which no client can tell from one.
        last_use_face_ = u.direction;
        using_ = &u;
        // InteractionResult.consumesAction
        const auto consumes = [](Used what) {
            return what == Used::kSuccess || what == Used::kSuccessServer || what == Used::kConsume;
        };
        item_took_ = u.hand != 0 || only_takes_items(block.kind);  // (the off hand is asked useItemOn alone)
        put_out_of_hand_.reset();
        const entity::Handle who = ents_.handle(pi);
        Used used = takes_click && !unknown ? use_block(pi, pos, clicked, held, u.hand, u.direction) : Used::kPass;
        using_ = nullptr;
        // (A sign's command may have taken players out, this one or one whose row it has now: the click is over.)
        if (UNLIKELY(ents_.resolve(who) != pi)) return;
        // A spectator: the menu of a block that has one opens (CONSUME), and nothing else comes
        // of the click - no arm swings (ServerPlayerGameMode.useItemOn).
        // (Whoever is none is told of: with the stack as it was before, "usedItemStack = itemStack.copy()".)
        if (p.spectator() && used != Used::kPass)
            used = Used::kConsume;
        else if (consumes(used))
            item_took_ ? Criteria::item_used_on_block(*this, pi, pos, held) : Criteria::default_block_use(*this, pi, pos);
        // ...then the item's useOn: of a block item BlockItem.place, of an egg SpawnEggItem.useOn,
        // of a honeycomb its own - and of any other Item.useOn, which asks the stack's transformer.
        // ItemStack.useOn: not of who may not build - an adventurer, a spectator -, but on what his stack's
        // CAN_PLACE_ON names. What was used is used up (ItemStack.consume, in each of them) and a
        // tool wears (hurtAndBreak: the axe) - but for a creative player. Nothing of a stack on its
        // cooldown: "if (itemStack.isEmpty() || player.getCooldowns().isOnCooldown(itemStack)) return PASS".
        if (used == Used::kPass && !unknown && !held.empty() && !on_cooldown(p, held) &&
            (LIKELY(p.may_build()) ||
             (!p.spectator() && Tables::names_block(*this, held, item::component::kCanPlaceOn, pos, pi)))) {
            if (held.info().kind == gen::item_kind::kSpawnEgg) {
                used = use_spawn_egg(pi, u, held);
                if (used != Used::kPass) consume(pi, u.hand);
            } else if (held.info().kind == gen::item_kind::kHoneycomb) {
                used = use_honeycomb(pi, u);
                if (used != Used::kPass) consume(pi, u.hand);
            } else if (held.info().kind == gen::item_kind::kBoneMeal) {
                used = use_bone_meal(pi, u);
                if (used != Used::kPass) consume(pi, u.hand);
            } else if (held.info().kind == gen::item_kind::kFlintAndSteel || held.info().kind == gen::item_kind::kFireCharge) {
                used = use_lighter(pi, u, held);  // (what it lit wore it, or used it up)
            } else if (held.info().kind == gen::item_kind::kEnderEye) {
                used = use_ender_eye(pi, u);  // server/blocks/portal_blocks.cpp (the eye it put in is used up)
            } else if (held.info().kind == gen::item_kind::kEndCrystal) {
                used = use_end_crystal(pi, u);  // server/end/crystals.cpp
            } else if (held.info().kind == gen::item_kind::kLead) {
                used = bind_led(pi, pos);  // server/entities/leashes.cpp
            } else if (held.info().kind == gen::item_kind::kBrush) {
                used = use_brush(pi, u.hand);  // server/blocks/brushing.cpp
            } else if (held.info().kind == gen::item_kind::kItemFrame || held.info().kind == gen::item_kind::kPainting) {
                used = hang_item(pi, u, held);  // server/entities/hanging.cpp
            } else if (held.info().kind == gen::item_kind::kCushion) {
                used = place_cushion(pi, u, held);  // server/entities/cushions.cpp
            } else if (held.info().kind == gen::item_kind::kArmorStand) {
                used = place_armor_stand(pi, u, held);  // server/entities/armor_stands.cpp
            } else if (held.info().kind == gen::item_kind::kPotion || held.info().kind == gen::item_kind::kSplashPotion ||
                       held.info().kind == gen::item_kind::kLingeringPotion) {
                used = use_potion_on(pi, u, held);  // server/items/bottles.cpp (water makes mud, and is used up)
            } else if (held.info().kind == gen::item_kind::kFireworkRocket) {
                used = use_rocket_on(pi, u, held);  // server/entities/fireworks.cpp
                if (used == Used::kSuccess) consume(pi, u.hand);
            } else if (held.info().kind == gen::item_kind::kMinecart) {
                used = use_minecart_on(pi, u, held);  // server/entities/minecarts.cpp
                if (used == Used::kSuccess) consume(pi, u.hand);
            } else if (held.info().kind == gen::item_kind::kDebugStick) {
                used = use_debug_stick(pi, u.hand, pos, true) ? Used::kSuccess : Used::kFail;  // server/items/debug_stick.cpp
            } else if (held.info().kind == gen::item_kind::kMap) {
                used = use_map(held, pos);  // server/items/maps.cpp
            } else if (held.info().kind == gen::item_kind::kCompass) {
                used = use_compass(pi, u, held);  // server/items/compasses.cpp (the one it bound is used up)
            } else if (held.info().kind == gen::item_kind::kShears) {
                used = use_shears(pi, u);  // server/blocks/growers.cpp (what they stopped wore them)
                if (used == Used::kPass) used = transform_block(pi, u, held);  // "return super.useOn(context)"
            } else if (place_block(pi, u, held)) {
                used = Used::kSuccess;
                consume(pi, u.hand);
                // SolidBucketItem.useOn: "player.setItemInHand(hand, BucketItem.getEmptySuccessItem(stack, player))" -
                // the bucket is empty, but a creative player's.
                if (held.info().kind == gen::item_kind::kSolidBucket && !p.instabuild()) {
                    (u.hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand]) =
                        ItemStack(gen::item::kBucket, 1);
                    put_out_of_hand_.emplace();
                    touch_inventory(pi);
                }
            } else {
                used = transform_block(pi, u, held);
            }
            // BlockItem.useOn, where neither placed nor transformed anything: "if (!result.consumesAction() &&
            // context.getItemInHand().has(DataComponents.CONSUMABLE)) return super.use(...)" - Item.use, which
            // begins to eat what is consumed (sweet berries on stone). Its client began to eat as well, and sends
            // no use_item after it. (PlaceOnFluidBlockItem's useOn is PASS. Not done: SolidBucketItem, a BlockItem too,
            // would empty the bucket of a consumable powder snow bucket that is begun on here.)
            if (used == Used::kPass && held.info().block != gen::kNoBlock && held.info().kind != gen::item_kind::kPlaceOnWater &&
                held.info().kind != gen::item_kind::kSolidBucket && item::edible_of(held).consumed())
                used = use_consumable(pi, held, u.hand);
            // ItemStack.useOn: "if (success.wasItemInteraction()) player.awardStat(Stats.ITEM_USED.get(usedItem))" - which every
            // useOn that succeeds is, a CONSUME too: of a painting that has no room, of a meal that is begun on (which is counted
            // once more when it is eaten). And applyAfterUseComponentSideEffects: its use_cooldown is on now, and not only when
            // that is eaten (its use_remainder asks for a stack that is smaller).
            if (consumes(used)) {
                award_stat(pi, stat::used(held.item()));
                after_use(pi, held, u.hand);
                Criteria::item_used_on_block(*this, pi, pos, held);
            }
        }
        // handleUseItemOn: "CriteriaTriggers.ANY_BLOCK_USE.trigger(player, pos, itemStack)" - of the stack it began with, as the
        // use has left it. (An empty hand's is nothing still, though what was taken out of the block may lie there.)
        if (consumes(used) && UNLIKELY(Criteria::heard(*this, pi, trigger::kAnyBlockUse))) {
            const ItemStack left = held.empty()       ? ItemStack()
                                   : put_out_of_hand_ ? *put_out_of_hand_
                                                      : (u.hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand]);
            Criteria::any_block_use(*this, pi, pos, left);
        }
        put_out_of_hand_.reset();
        // Only a Success swings - SUCCESS, or SUCCESS_SERVER: the client did not know it would (a sign
        // whose editor opens) and is shown its own arm with everybody else. CONSUME does not.
        if (used == Used::kSuccess || used == Used::kSuccessServer)
            swing_for_use(pi, u.hand, held.interact_swing(), used == Used::kSuccessServer);
        // ...and who would have put something over the top of the world or under its bottom, and nothing came of the click, is
        // told how far one may build - of the top twice over: that is asked in both of the branches that stand twice.
        const bool over = u.direction == world::kUp && pos.y >= world_.max_y();
        const bool under = u.direction == world::kDown && pos.y <= world_.min_y();
        if (UNLIKELY(over || under) && (used == Used::kPass || used == Used::kFail)) {
            // wasBlockPlacementAttempt: a BlockItem, or a BucketItem that is not empty, or (26.4) what lights a fire, and not on
            // its cooldown. (One with a fish in it is such a bucket, too - "bucket.getContent() != Fluids.EMPTY": all but a
            // sulfur cube's.)
            const bool bucket = (held.info().kind == gen::item_kind::kBucket && held.item() != gen::item::kBucket) ||
                                (held.info().kind == gen::item_kind::kMobBucket && held.item() != gen::item::kSulfurCubeBucket);
            // "item instanceof FlintAndSteelItem || item instanceof FireChargeItem"
            const bool lights =
                held.info().kind == gen::item_kind::kFlintAndSteel || held.info().kind == gen::item_kind::kFireCharge;
            if (!held.empty() && (held.info().block != gen::kNoBlock || bucket || lights) && !on_cooldown(p, held))
                for (u32 i = 0; i < (over ? 2u : 1u); ++i) build_limit_message(pi, over);
        }
    }
    // Whatever happened, the client predicted something: tell it what the two blocks it may have
    // touched really are.
    const BlockPos next{pos.x + world::kStepX[u.direction], pos.y + world::kStepY[u.direction],
                        pos.z + world::kStepZ[u.direction]};
    send(pi, cb::BlockUpdate{pos.x, pos.y, pos.z, state_for_client(pos)});
    send(pi, cb::BlockUpdate{next.x, next.y, next.z, state_for_client(next)});
}

// handleUseItem + ServerPlayerGameMode.useItem: the right click on no block. The client predicted
// with a sequence like any other, and it turned the player the way it looks now.
void Game::on_use_item(u32 pi, const sb::UseItem& u) {
    Player& p = players_[pi];
    if (!client_loaded(p)) return;
    if (UNLIKELY(u.sequence < 0)) return kick_failed(pi);  // ackBlockChangesUpTo: "Expected packet sequence nr >= 0"
    ack(pi, u.sequence);
    acted(pi);
    const Inventory& inv = p.menu.inv;
    if ((u.hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand]).empty()) return;
    // absSnapRotationTo(wrapDegrees(yRot), wrapDegrees(xRot)); Entity.setYRot / setXRot pass over
    // what is not finite.
    if (std::isfinite(u.yaw)) ents_.yaw[pi] = wrap_degrees(u.yaw);
    if (std::isfinite(u.pitch)) ents_.pitch[pi] = std::clamp(wrap_degrees(u.pitch), -90.0f, 90.0f);
    // Item.use of what it holds: a bucket's, a spawn egg's. (The stack is copied: what it does
    // may give the inventory another.) Nothing else implemented answers anything but PASS.
    const ItemStack held = u.hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    const u32 kind = held.info().kind;
    // ServerPlayerGameMode.useItem: PASS for a spectator and for what is on its cooldown, before anything.
    if (p.spectator() || on_cooldown(p, held)) return;
    // ItemStack.use: "isInstantlyUsed = getUseDuration(player) <= 0" - what is done as it is used, and not held up or eaten,
    // leaves behind it what a use of it leaves (applyAfterUseComponentSideEffects), where something came of it.
    const bool at_once = item::use_duration(held) <= 0;
    const auto done = [&] {
        if (at_once) after_use(pi, held, u.hand);
    };
    // ServerPlayerGameMode.useItem: "if (resultStack == itemStack && resultStack.getCount() == oldCount && ... &&
    // resultStack.getDamageValue() == oldDamage) return result; ... if (!player.isUsingItem())
    // player.inventoryMenu.sendAllDataToRemote()": where the hand holds another stack than it did, less of it - which is not so
    // of a creative player's - or one that is more worn, the whole menu is told anew.
    const auto told_anew = [&] {
        const ItemStack& now = u.hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
        if (p.use.remaining > 0 ||
            (now.item() == held.item() && now.count() == held.count() && item::damage_value(now) == item::damage_value(held)))
            return false;
        resend_menu(pi);
        return true;
    };
    // Item.use, of what has no use of its own, asks the components: what is consumed is begun on -
    // CONSUME, which swings no arm; and while it is used its client is sent nothing of its menu.
    // (PlaceOnFluidBlockItem.use, of who looks at nothing: "return super.use(level, player, hand)", Item's.)
    const bool by_components = !item::uses_itself(held) || (kind == gen::item_kind::kPlaceOnWater && held.has_patch() &&
                                                            !pov_hit(pi, world::ClipFluid::kSourceOnly).hit);
    if (by_components && item::edible_of(held).consumed()) {
        if (use_consumable(pi, held, u.hand) != Used::kConsume || !at_once) return;
        done();
        told_anew();
        return;
    }
    // ...then what is worn goes on (Equippable.swapWithEquipmentSlot), in the place of what was.
    if (by_components && held.equip_slot() != item::kNoEquipSlot && item::swappable(held)) {
        if (use_equippable(pi, held, u.hand) != Used::kSuccess) return;
        done();
        swing_for_use(pi, u.hand, held.interact_swing(), false);
        // ServerPlayerGameMode.useItem: where the hand holds another stack than it used, the whole
        // menu is told anew (sendAllDataToRemote); else what changed is, as with any tick.
        if (!item::matches(held, u.hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand]))
            resend_menu(pi);
        else
            tell_menu(pi);
        dirty_[pi] |= kEquipDirty;
        return;
    }
    // ...what blocks is held up (BLOCKS_ATTACKS: a shield) - "player.startUsingItem(hand); return CONSUME" -
    if (by_components && item::blocks_attacks(held)) {
        start_using(pi, u.hand, item::use_duration(held));
        return;
    }
    // ...a weapon that is held out (KINETIC_WEAPON: a spear) is held out - "player.startUsingItem(hand);
    // kineticWeapon.makeSound(player); return CONSUME" - for as long as the button is down.
    if (item::Kinetic k; by_components && item::kinetic_of(held, k)) {
        start_using(pi, u.hand, item::use_duration(held));
        if (k.sound) play_sound(k.sound, pi, cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f, 1.0f, pi);
        return;
    }
    // BowItem.use: drawn - "player.startUsingItem(hand); return CONSUME" - by who has an arrow to shoot, or
    // everything (FAIL otherwise: nothing).
    if (kind == gen::item_kind::kBow) {
        if (find_arrows(pi, held) != kNoArrows) start_using(pi, u.hand, kWeaponUse);
        return;
    }
    // CrossbowItem.use: shot if it is loaded, drawn if it is not (server/items/ranged_weapons.cpp).
    if (kind == gen::item_kind::kCrossbow) {
        use_crossbow(pi, held, u.hand);
        return;
    }
    // BundleItem.use: "player.startUsingItem(hand); return SUCCESS" - held up, for its contents to fall out - and the arm swings.
    if (kind == gen::item_kind::kBundle) {
        start_using(pi, u.hand, kBundleTicks);
        swing_for_use(pi, u.hand, held.interact_swing(), false);
        return;
    }
    // WritableBookItem.use, WrittenBookItem.use: "player.openItemGui(itemStack, hand); return SUCCESS".
    if (kind == gen::item_kind::kBook) {
        if (!may_use(pi, held)) return;
        open_book(pi, u.hand);
        award_stat(pi, stat::used(held.item()));
        done();
        swing_for_use(pi, u.hand, held.interact_swing(), false);
        return;
    }
    // InstrumentItem.use, SpyglassItem.use: held up, and heard (server/items/held_up.cpp). CONSUME: no arm swings.
    if (kind == gen::item_kind::kInstrument || kind == gen::item_kind::kSpyglass) {
        if (kind == gen::item_kind::kSpyglass) return raise_spyglass(pi, u.hand);
        return play_instrument(pi, held, u.hand);
    }
    // What is thrown - a snowball, an egg, a ball of ice, a pearl, a bottle: a throw is no building.
    if (kind == gen::item_kind::kSnowball || kind == gen::item_kind::kEgg || kind == gen::item_kind::kIceBall ||
        kind == gen::item_kind::kEnderPearl || kind == gen::item_kind::kSplashPotion ||
        kind == gen::item_kind::kLingeringPotion || kind == gen::item_kind::kExperienceBottle) {
        if (!may_use(pi, held)) return;  // (its components become the thing's that flies - and of a potion the cloud's)
        if (throw_item(pi, held, u.hand) == Used::kSuccess) done();
        told_anew();
        swing_for_use(pi, u.hand, held.interact_swing(), false);  // (its own client predicted that)
        dirty_[pi] |= kEquipDirty;
        return;
    }
    // FireworkRocketItem.use: held on to by who glides, and nothing by anybody else (server/entities/fireworks.cpp).
    if (kind == gen::item_kind::kFireworkRocket) {
        if (!use_rocket(pi, held, u.hand)) return;
        done();
        told_anew();
        swing_for_use(pi, u.hand, held.interact_swing(), false);
        dirty_[pi] |= kEquipDirty;
        return;
    }
    // TridentItem.use, WindChargeItem.use, EnderEyeItem.use, FishingRodItem.use, BoatItem.use: each in a file of its own,
    // server/entities/; FoodOnAStickItem.use: server/mobs/mounts.cpp.
    if (kind == gen::item_kind::kTrident || kind == gen::item_kind::kWindCharge || kind == gen::item_kind::kEnderEye ||
        kind == gen::item_kind::kFishingRod || kind == gen::item_kind::kBoat || kind == gen::item_kind::kFoodOnAStick) {
        if (!may_use(pi, held)) return;
        const Used used = kind == gen::item_kind::kTrident        ? use_trident(pi, held, u.hand)
                          : kind == gen::item_kind::kWindCharge   ? use_wind_charge(pi, held, u.hand)
                          : kind == gen::item_kind::kEnderEye     ? throw_ender_eye(pi, held, u.hand)
                          : kind == gen::item_kind::kBoat         ? use_boat(pi, held, u.hand)
                          : kind == gen::item_kind::kFoodOnAStick ? use_food_on_stick(pi, held, u.hand)
                                                                  : use_fishing_rod(pi, held, u.hand);
        // (kPass and kFail: nothing was done; one that is held up - CONSUME, a trident - swings no arm.)
        if (used != Used::kSuccess && used != Used::kSuccessServer) return;
        done();
        told_anew();  // (who threw an eye holds its hand up: not then)
        swing_for_use(pi, u.hand, held.interact_swing(), used == Used::kSuccessServer);
        dirty_[pi] |= kEquipDirty;
        return;
    }
    // EmptyMapItem.use: a map of where its holder stands. BottleItem.use: breath, or water.
    if (kind == gen::item_kind::kEmptyMap || kind == gen::item_kind::kBottle) {
        if (const Used used = kind == gen::item_kind::kBottle ? use_bottle(pi, u.hand) : use_empty_map(pi, u.hand);
            used == Used::kFail || used == Used::kPass)
            return;
        done();
        if (!told_anew()) tell_menu(pi);
        swing_for_use(pi, u.hand, held.interact_swing(), false);
        dirty_[pi] |= kEquipDirty;
        return;
    }
    // KnowledgeBookItem.use (server/records/recipe_book.cpp): used up, whatever it says, and its menu is told anew for that.
    if (kind == gen::item_kind::kKnowledgeBook) {
        if (!may_use(pi, held)) return;
        const Used used = use_knowledge_book(pi, held, u.hand);
        if (used == Used::kSuccess) done();
        if (!told_anew()) tell_menu(pi);
        if (used == Used::kSuccess) swing_for_use(pi, u.hand, held.interact_swing(), false);
        dirty_[pi] |= kEquipDirty;
        return;
    }
    // (A bucket and an egg both ask Player.mayUseItemAt of what they look at, and FAIL. What is put on water asks nobody:
    // PlaceOnFluidBlockItem.use is no ItemStack.useOn.)
    const Used used = kind == gen::item_kind::kBucket         ? use_bucket(pi, held, u.hand)
                      : kind == gen::item_kind::kMobBucket    ? use_mob_bucket(pi, held, u.hand)
                      : kind == gen::item_kind::kSpawnEgg     ? use_spawn_egg(pi, held)
                      : kind == gen::item_kind::kPlaceOnWater ? place_on_water(pi, held, u.hand)
                                                              : Used::kPass;
    if (used == Used::kPass) return;
    if (used == Used::kConsume) {  // (what is put on water, where it cannot be, is begun to be eaten: as `by_components` has it)
        if (at_once) done(), told_anew();
        return;
    }
    if (kind == gen::item_kind::kSpawnEgg) consume(pi, u.hand);
    if (used == Used::kSuccess || used == Used::kSuccessServer) done();
    swing_for_use(pi, u.hand, held.interact_swing(), used == Used::kSuccessServer);
    // Player.inventoryMenu.broadcastChanges comes with the player's tick; what the hand holds is
    // what the use made of it (a creative player keeps its bucket: ItemUtils.createFilledResult).
    tell_menu(pi);
    dirty_[pi] |= kEquipDirty;
}

// Equippable.swapWithEquipmentSlot: the stack in the hand goes where it is worn, and what was
// worn there comes into the hand - or, of a stack of several, one of them goes on and what was
// worn goes into the inventory. Not onto what the curse of binding holds (but a creative
// player's), and not for the same thing again.
Game::Used Game::use_equippable(u32 pi, const ItemStack& held, u32 hand) {
    Player& p = players_[pi];
    Inventory& inv = p.menu.inv;
    const u32 slot = held.equip_slot();
    // "!player.canUseSlot(slot) || !canBeEquippedBy(player.typeHolder())": a player has all the slots there are, an animal's too;
    // what an animal wears is made for no player.
    if (!held.players_may_wear()) return Used::kPass;
    static constexpr u8 kSlots[item::equip::kCount] = {0,           inv::kOffhand, inv::kFeet, inv::kLegs,
                                                       inv::kChest, inv::kHead,    inv::kBody, inv::kSaddle};
    ItemStack& in_hand = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    ItemStack& worn = slot == item::equip::kMainhand ? inv.selected_item() : inv.items[kSlots[slot]];
    const bool creative = p.mode == GameType::kCreative;
    if ((item::enchantments_do(worn, gen::combat::kDoesPreventArmorChange) && !creative) ||
        item::same_item_same_components(in_hand, worn))
        return Used::kFail;
    award_stat(pi, stat::used(in_hand.item()));
    const ItemStack before = worn;
    if (in_hand.count() <= 1) {
        ItemStack to_hand = worn.empty() ? (creative ? in_hand : ItemStack()) : std::move(worn);
        worn = in_hand;
        if (!(creative && to_hand.empty())) in_hand = std::move(to_hand);
    } else {
        ItemStack to_inventory = std::move(worn);
        worn = in_hand;  // consumeAndReturn(1, player)
        worn.set_count(1);
        if (!creative) in_hand.shrink(1);
        if (!to_inventory.empty()) {
            inv.add(-1, to_inventory, false);
            if (!to_inventory.empty()) drop(pi, std::move(to_inventory), false, true);
        }
    }
    // Player.setItemSlot -> LivingEntity.onEquipItem: what went on is heard, by everybody.
    if (!item::same_item_same_components(before, worn) && worn.equip_slot() == slot)
        play_sound(item::equip_sound(worn), pi, cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f, 1.0f);
    if (!item::same_item_same_components(before, worn) && item::humanoid_armor(slot))  // (Player.doesEmitEquipEvent)
        game_event_of(events::kEquip, pi);
    return Used::kSuccess;
}

// BlockBehaviour.canBeReplaced(state, context): replaceable, and not by its own item - or what the block's
// class says: a slab that has room for its other half, one more of what is several to a block. `clicked`:
// BlockPlaceContext.replacingClickedOnBlock().
bool Game::can_be_replaced(u32 pi, BlockState s, const ItemStack& held, const sb::UseItemOn& u, bool clicked) const {
    const world::BlockInfo& b = world::block_info_of(s);
    switch (b.kind) {
        case gen::block_kind::kSlab: return slab_can_be_replaced(s, held, u, clicked);
        case gen::block_kind::kSegmented: {
            // SegmentableBlock.canBeReplaced: by one more of itself, while it holds fewer than four
            // and the player does not sneak - or as any block (leaf litter gives way, petals do not).
            const bool full = (s - b.first_state) % gen::props::flower_bed::kFacingStride == 3;
            if (!placer_sneaks(pi) && b.item == held.item() && !full) return true;
            return world::is_replaceable(s) && b.item != held.item();
        }
        // SeaPickleBlock.canBeReplaced: by one more of itself, while it holds fewer than four and the player does
        // not sneak. CandleBlock's: the same.
        case gen::block_kind::kSeaPickle: return !placer_sneaks(pi) && b.item == held.item() && sea_pickles(s, b) < 4;
        case gen::block_kind::kCandle: return !placer_sneaks(pi) && b.item == held.item() && candles(s, b) < 4;
        case gen::block_kind::kTurtleEgg:  // TurtleEggBlock's: the same
            return !placer_sneaks(pi) && b.item == held.item() && (s - b.first_state) / gen::props::turtle_egg::kEggsStride < 3;
        // VineBlock.canBeReplaced: by anything - its own item too - while it has a face to spare.
        case gen::block_kind::kVine: return std::popcount(static_cast<u32>(b.state_count - 1 - (s - b.first_state))) < 5;
        case gen::block_kind::kSnowLayer:
        case gen::block_kind::kMultiface:
        case gen::block_kind::kScaffolding: return attached_replaceable(s, b, held.item(), u.direction, clicked);
        case gen::block_kind::kPitcherCrop: return false;  // PitcherCropBlock.canBeReplaced: by nothing
        default: return world::is_replaceable(s) && !(b.flags & block_flag::kCustomReplace) && b.item != held.item();
    }
}

// ...and to a block that is set into it by nobody's hand (a block that lands: "canBeReplaced(new
// DirectionalPlaceContext(..., ItemStack.EMPTY, ...))").
bool Game::gives_way(BlockState s) const {
    const world::BlockInfo& b = world::block_info_of(s);
    switch (b.kind) {
        case gen::block_kind::kSegmented: return world::is_replaceable(s);
        case gen::block_kind::kSnowLayer:
        case gen::block_kind::kMultiface:
        case gen::block_kind::kScaffolding: return attached_replaceable(s, b, 0, world::kUp, false);
        case gen::block_kind::kPitcherCrop: return false;
        default: return world::is_replaceable(s) && !(b.flags & block_flag::kCustomReplace);
    }
}

// PlaceOnFluidBlockItem.use: its block goes on the water its holder looks at - a source - as if the block over
// that water had been clicked (BlockItem.useOn: and where it cannot be, its stack makes of the block that is there what its
// `block_transformer` says, or, being consumed, is begun to be eaten). It counts as used, and who would have put it over the top
// of the world is told how far one may build.
Game::Used Game::place_on_water(u32 pi, const ItemStack& held, u32 hand) {
    const world::ClipHit hit = pov_hit(pi, world::ClipFluid::kSourceOnly);
    if (!hit.hit) return Used::kPass;
    sb::UseItemOn u{};
    u.hand = hand;
    u.pos = {hit.x, hit.y + 1, hit.z};
    u.direction = hit.face;
    u.cursor_x = static_cast<float>(hit.at[0] - hit.x), u.cursor_y = static_cast<float>(hit.at[1] - (hit.y + 1));
    u.cursor_z = static_cast<float>(hit.at[2] - hit.z);
    Used used = Used::kPass;
    if (place_block(pi, u, held, true)) {
        consume(pi, hand);
        used = Used::kSuccess;
    } else if (transform_block(pi, u, held) == Used::kSuccess) {  // Item.useOn, of a stack that says it is an axe
        used = Used::kSuccess;
    } else if (item::edible_of(held).consumed() && use_consumable(pi, held, hand) == Used::kConsume) {
        used = Used::kConsume;
    }
    if (used != Used::kPass)
        award_stat(pi, stat::used(held.item()));
    else if (u.pos.y > world_.max_y())
        build_limit_message(pi, true);
    return used;
}

// BlockItem.place
bool Game::place_block(u32 pi, const sb::UseItemOn& u, const ItemStack& held, bool from_use) {
    const world::ItemInfo& item = held.info();
    if (item.block == gen::kNoBlock) return false;  // not a block item; other items' useOn() is not implemented
    const world::BlockInfo& block = world::block_info(item.block);
    const u32 kind = block.flags & block_flag::kPlaceMask;
    // (A stack with components may ask for something of the block entity that is not done here:
    // can_apply_item_to_block.)
    // (SolidBucketItem: a BlockItem with a sound of its own - the bucket of powder snow.)
    const bool solid_bucket = item.kind == gen::item_kind::kSolidBucket;
    // (PlaceOnFluidBlockItem.useOn is "PASS": its block is placed by its use alone. ScaffoldingBlockItem: a BlockItem
    // that says where the piece goes.)
    const bool on_water = item.kind == gen::item_kind::kPlaceOnWater, scaffolding = item.kind == gen::item_kind::kScaffolding;
    if (on_water != from_use) return false;
    // (Its components become the block entity's. Nobody's is asked, and pays, behind all that refuses it: below.)
    if (kind != block_flag::kPlaceNone && pi != kNone && !may_use(pi, held)) return false;
    if (kind == block_flag::kPlaceNone ||
        !((item.flags & (item_flag::kPlainBlockItem | item_flag::kStandingAndWall | item_flag::kDoubleHigh)) || solid_bucket ||
          on_water || scaffolding) ||
        (pi != kNone && !can_apply_item_to_block(item.block, held))) {
        LOG_DEBUG("%s: placing %.*s is not implemented yet", pi == kNone ? "a dispenser" : players_[pi].name.c_str(),
                  static_cast<int>(world::block_name(item.block).size()), world::block_name(item.block).data());
        return false;
    }
    const auto replaceable = [&](BlockState s, bool clicked) { return can_be_replaced(pi, s, held, u, clicked); };
    // BlockPlaceContext: into the clicked block if that can be replaced, otherwise against its
    // face (canPlace: into what is there, if that can be replaced).
    BlockPos at = u.pos;
    const bool replacing = replaceable(world_.block(at.x, at.y, at.z), true);
    if (!replacing) {
        // DirectionalPlaceContext.canPlace: the block before it gives way, or nothing is placed. (It asks it once more, and by
        // then `replacingClickedOnBlock()` is the no of the first time: of whatever half a slab is there another makes a whole
        // one.)
        if (pi != kNone)
            at = {at.x + world::kStepX[u.direction], at.y + world::kStepY[u.direction], at.z + world::kStepZ[u.direction]};
        if (!replaceable(state_for_client(at), false)) return false;
    }
    if (scaffolding && !scaffolding_place_at(pi, u, held, at)) return false;  // ScaffoldingBlockItem.updatePlacementContext
    // DoorBlock / DoublePlantBlock.getStateForPlacement: a block of two halves needs the block above
    // to give way as well, under the build height's last block.
    if (two_halves(block.kind) && !(at.y < world_.max_y() && replaceable(state_for_client({at.x, at.y + 1, at.z}), replacing)))
        return false;
    // AbstractBedBlock.getStateForPlacement: the head lies beyond the foot, the way the player looks,
    // and what is there has to give way.
    if (kind == block_flag::kPlaceBed) {
        const u32 facing = placer_looks(pi);
        const BlockPos head{at.x + world::kStepX[facing], at.y, at.z + world::kStepZ[facing]};
        if (!replaceable(state_for_client(head), false) || !in_border(head)) return false;
    }
    // (A growing plant's head is of an age that is drawn: not a question to ask twice.)
    const BlockState state = kind == block_flag::kPlaceGrowing ? growing_for_placement(block, at)
                                                               : state_for_placement(pi, u, block, kind, at, replacing);
    if (state == world::Section::kNoState) return false;  // getPlacementState: null
    // CoralBlock.getStateForPlacement asks for the tick it dies at, before it is anywhere.
    if (kind == block_flag::kPlaceCoralBlock) coral_die_tick(state, at);
    // BlockItem.canPlace: the block can be there (canSurvive), and nobody stands there. (ScaffoldingBlockItem.
    // mustSurvive is false - a piece nothing holds is placed, and falls - and to a block that is being placed
    // scaffolding has no collision shape: "context.isPlacement()".)
    if (scaffolding ? false : (!can_survive(state, at) || obstructed(state, at))) return false;
    if (pi == kNone) {
        // (And what a stack has that cannot be read is not read again for the next that would place it: nobody_places_.over.)
        nobody_places_.over = !dispenser_may_use(held) || !can_apply_item_to_block(item.block, held);
        if (nobody_places_.over) return false;
    }
    if (item.flags & item_flag::kDoubleHigh) clear_for_upper_half(at);  // DoubleHighBlockItem.placeBlock
    if (!set_block(at, state)) return false;                            // above or below the build height
    // What the stack carries for the block and its block entity: its components, a tag.
    const world::BlockInfo& placed = world::block_info_of(world_.block(at.x, at.y, at.z));
    // (A stack without a patch has its item's components all the same: a decorated pot's four bricks.)
    if ((held.has_patch() || placed.kind == gen::block_kind::kDecoratedPot) &&
        world::block_of(world_.block(at.x, at.y, at.z)) == world::block_of(state))
        apply_item_to_block(at, held, pi);
    if (world::block_of(world_.block(at.x, at.y, at.z)) == world::block_of(state)) {  // setPlacedBy
        if (sign_kind(placed.kind) && pi != kNone) sign_placed(pi, at);  // ("if (by instanceof Player player && ...")
        // WitherSkullBlock.setPlacedBy: the third skull on a T of soul sand is a wither (server/blocks/golems.cpp).
        if (head_kind(placed.kind)) try_spawn_wither(at);
        // The upper half of what has two (DoorBlock, DoublePlantBlock): as the lower one is now.
        if (placed.kind == gen::block_kind::kDoor) door_placed(at, world_.block(at.x, at.y, at.z));
        if (two_halves(placed.kind) && placed.kind != gen::block_kind::kDoor)
            double_plant_placed(at, world_.block(at.x, at.y, at.z));
        if (placed.kind == gen::block_kind::kBed) bed_placed(at, world_.block(at.x, at.y, at.z));
        if (placed.kind == gen::block_kind::kMossyCarpet) mossy_placed(at, world_.block(at.x, at.y, at.z));
        if ((placed.flags & block_flag::kPlaceMask) == block_flag::kPlaceRedstone)
            redstone_placed_by(pi, at, world_.block(at.x, at.y, at.z), placed);
        // CommandBlock.setPlacedBy: what it is told of the stack is whether that held block entity data.
        if (placed.kind == gen::block_kind::kCommandBlock)
            command_block_placed_by(at,
                                    item::effective(held, item::component::kBlockEntityData).state == item::Patches::State::kSet);
        if (pi != kNone) Criteria::placed_block(*this, pi, at, held);
    }
    // BlockItem.place: Level.playSound(player, pos, getPlaceSound(placedState.getSounds(level)), ...) - the sound
    // of the state that is there now, if it has one, at the middle of the block, for everyone but the player
    // (its client made the sound when it predicted the block). Vanilla's floats, as written.
    // (BlockItem.getPlaceSound: SolidBucketItem's own.)
    const world::BlockSounds& heard = world::sounds_of(world_.block(at.x, at.y, at.z));
    play_sound(solid_bucket ? static_cast<u32>(gen::sound::kItemBucketEmptyPowderSnow) : heard.place, cb::Sound::kSourceBlocks,
               at.x + 0.5, at.y + 0.5, at.z + 0.5, (heard.volume + 1.0f) / 2.0f, heard.pitch * 0.8f, pi);
    game_event(events::kBlockPlace, at, pi, world_.block(at.x, at.y, at.z));  // (placedState)
    return true;
}

// PlaceBlockDispenseBehavior: whatever a block item places, before the dispenser at `pos` - as BlockItem.place does it for
// nobody (DirectionalPlaceContext): turned the dispenser's way, on the block's floor where there is something under it, else on
// its face. kDone: it was placed, and the stack is one smaller. (kStopped: the dispensers' purse is empty.)
Game::Dispensed Game::dispense_block(BlockPos pos, u32 facing, ItemStack& stack) {
    const BlockPos front{pos.x + world::kStepX[facing], pos.y + world::kStepY[facing], pos.z + world::kStepZ[facing]};
    if (front.y < world_.min_y() || front.y > world_.max_y()) return Dispensed::kFailed;
    sb::UseItemOn u{};
    u.pos = front;
    // "level.isEmptyBlock(relativePos.below()) ? facing : Direction.UP", clicked at Vec3.atBottomCenterOf(pos)
    u.direction = world::is_air(state_for_client({front.x, front.y - 1, front.z})) ? facing : u32{world::kUp};
    u.cursor_x = 0.5f, u.cursor_y = 0.0f, u.cursor_z = 0.5f;
    nobody_places_ = {facing, &stack, false};
    // (PlaceOnFluidBlockItem.place is BlockItem's: that a hand's click on a block places none is its useOn's.)
    const bool placed = place_block(kNone, u, stack, stack.info().kind == gen::item_kind::kPlaceOnWater);
    const bool over = nobody_places_.over;
    nobody_places_ = {};
    if (!placed) return over ? Dispensed::kStopped : Dispensed::kFailed;
    stack.shrink(1);
    return Dispensed::kDone;
}

// BlockPlaceContext.getRotation; DirectionalPlaceContext's: "direction.get2DDataValue() * 90", which of up and down is -1.
float Game::placer_turn(u32 pi) const {
    if (LIKELY(pi != kNone)) return ents_.yaw[pi];
    static constexpr float kTurn[6] = {-90.0f, -90.0f, 180.0f, 0.0f, 90.0f, 270.0f};
    return kTurn[nobody_places_.direction];
}

const ItemStack& Game::placer_holds(u32 pi, u32 hand) const {
    if (pi == kNone) return *nobody_places_.stack;
    const Inventory& inv = players_[pi].menu.inv;
    return hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
}

// Direction.orderedByNearest(player): the six directions, the one it looks along most first. Of nobody:
// DirectionalPlaceContext.getNearestLookingDirections, down ahead of all.
void Game::nearest_looking_directions(u32 pi, u32 out[6]) const {
    if (UNLIKELY(pi == kNone)) {
        using namespace world;
        static constexpr u8 kOrder[6][6] = {
            {kDown, kNorth, kEast, kSouth, kWest, kUp}, {kDown, kUp, kNorth, kEast, kSouth, kWest},
            {kDown, kNorth, kEast, kWest, kUp, kSouth}, {kDown, kSouth, kEast, kWest, kUp, kNorth},
            {kDown, kWest, kSouth, kUp, kNorth, kEast}, {kDown, kEast, kSouth, kUp, kNorth, kWest}};
        std::copy_n(kOrder[nobody_places_.direction], 6, out);
        return;
    }
    const float pitch = ents_.pitch[pi] * 0.017453292f, yaw = -ents_.yaw[pi] * 0.017453292f;
    const float pitch_sin = phys::mth_sin(static_cast<double>(pitch)), pitch_cos = phys::mth_cos(static_cast<double>(pitch));
    const float yaw_sin = phys::mth_sin(static_cast<double>(yaw)), yaw_cos = phys::mth_cos(static_cast<double>(yaw));
    const bool x_pos = yaw_sin > 0.0f, y_pos = pitch_sin < 0.0f, z_pos = yaw_cos > 0.0f;
    const float x_yaw = x_pos ? yaw_sin : -yaw_sin, y_mag = y_pos ? -pitch_sin : pitch_sin, z_yaw = z_pos ? yaw_cos : -yaw_cos;
    const float x_mag = x_yaw * pitch_cos, z_mag = z_yaw * pitch_cos;
    const u32 ax = x_pos ? world::kEast : world::kWest, ay = y_pos ? world::kUp : world::kDown,
              az = z_pos ? world::kSouth : world::kNorth;
    const auto make = [&](u32 a, u32 b, u32 c) {  // makeDirectionArray
        out[0] = a, out[1] = b, out[2] = c, out[3] = world::opposite(c), out[4] = world::opposite(b), out[5] = world::opposite(a);
    };
    if (x_yaw > z_yaw) {
        if (y_mag > x_mag)
            make(ay, ax, az);
        else if (z_mag > y_mag)
            make(ax, az, ay);
        else
            make(ax, ay, az);
    } else if (y_mag > z_mag) {
        make(ay, az, ax);
    } else if (x_mag > y_mag) {
        make(az, ax, ay);
    } else {
        make(az, ay, ax);
    }
}

// BlockPlaceContext.getNearestLookingDirections: the directions the player looks along, nearest
// first - but against a face, into that face comes first.
void Game::placement_directions(u32 pi, u32 face, bool replacing_clicked, u32 out[6]) const {
    nearest_looking_directions(pi, out);
    if (replacing_clicked || pi == kNone) return;  // (DirectionalPlaceContext's: whatever gives way)
    const u32 into = world::opposite(face);
    u32 index = 0;
    while (index < 6 && out[index] != into) ++index;
    if (index > 0 && index < 6) {
        for (u32 i = index; i > 0; --i) out[i] = out[i - 1];
        out[0] = into;
    }
}

// Block.getStateForPlacement (and, for a torch, StandingAndWallBlockItem.getPlacementState): the
// state a block of this placement kind is placed as at `at`; Section::kNoState: it cannot be.
BlockState Game::state_for_placement(u32 pi, const sb::UseItemOn& u, const world::BlockInfo& block, u32 kind, BlockPos at,
                                     bool replacing_clicked) const {
    switch (kind) {
        case block_flag::kPlaceAxis: return block.alt[kAxisOf[u.direction]];  // RotatedPillarBlock
        case block_flag::kPlaceSnowy: {                                       // SnowyBlock
            const BlockState above = state_for_client({at.x, at.y + 1, at.z});
            return block.alt[world::is(above, world::tag::block::kSnow) ? 1 : 0];
        }
        case block_flag::kPlaceFacing: {  // AbstractFurnaceBlock: facing the one who places it, unlit
            const u32 facing = world::opposite(placer_looks(pi));
            return static_cast<BlockState>(block.first_state + (facing - world::kNorth) * gen::props::furnace::kFacingStride + 1);
        }
        case block_flag::kPlaceChest: return chest_for_placement(pi, block, at, u.direction);
        case block_flag::kPlaceBarrel: {                         // BarrelBlock: its lid towards the one who places it, shut
            static constexpr u8 kIndex[6] = {5, 4, 0, 2, 3, 1};  // facing: north, east, south, west, up, down
            u32 dirs[6];
            nearest_looking_directions(pi, dirs);  // BlockPlaceContext.getNearestLookingDirection: whatever face was clicked
            return static_cast<BlockState>(gen::props::barrel::kFirst +
                                           kIndex[world::opposite(dirs[0])] * gen::props::barrel::kFacingStride + 1);
        }
        case block_flag::kPlaceTorch: {
            u32 dirs[6];
            placement_directions(pi, u.direction, replacing_clicked, dirs);
            // WallTorchBlock.getStateForPlacement: on the first wall it looks at that holds it.
            BlockState wall = world::Section::kNoState;
            for (const u32 dir : dirs) {
                if (dir < world::kNorth) continue;
                const BlockState s = static_cast<BlockState>(block.alt[1] + (world::opposite(dir) - world::kNorth));
                if (can_survive(s, at)) {
                    wall = s;
                    break;
                }
            }
            // StandingAndWallBlockItem.getPlacementState: looking down first it stands, else it hangs
            // on that wall; never from above (attachmentDirection DOWN).
            for (const u32 dir : dirs) {
                if (dir == world::kUp) continue;
                const BlockState possible = dir == world::kDown ? block.alt[0] : wall;
                if (possible != world::Section::kNoState && can_survive(possible, at)) return possible;
            }
            return world::Section::kNoState;
        }
        case block_flag::kPlaceRedstoneTorch: {  // the same, of a wall block whose facings are two states apart (lit, not)
            u32 dirs[6];
            placement_directions(pi, u.direction, replacing_clicked, dirs);
            BlockState wall = world::Section::kNoState;
            for (const u32 dir : dirs) {
                if (dir < world::kNorth) continue;
                const BlockState s = static_cast<BlockState>(block.alt[1] + (world::opposite(dir) - world::kNorth) *
                                                                                gen::props::redstone_wall_torch::kFacingStride);
                if (can_survive(s, at)) {
                    wall = s;
                    break;
                }
            }
            for (const u32 dir : dirs) {
                if (dir == world::kUp) continue;
                const BlockState possible = dir == world::kDown ? block.alt[0] : wall;
                if (possible != world::Section::kNoState && can_survive(possible, at)) return possible;
            }
            return world::Section::kNoState;
        }
        case block_flag::kPlaceRedstone:
            return redstone_for_placement(pi, u, block, at, replacing_clicked);  // server/redstone/switches.cpp
        case block_flag::kPlaceSign:
        case block_flag::kPlaceHangingSign: return sign_for_placement(pi, u, block, kind, at, replacing_clicked);
        case block_flag::kPlaceCluster: {  // AmethystClusterBlock: on the clicked face, wet in a source of water
            static constexpr u8 kIndex[6] = {5, 4, 0, 2, 3, 1};  // facing: north, east, south, west, up, down
            const bool wet = world::holds_water_source(state_for_client(at));
            return static_cast<BlockState>(block.first_state + kIndex[u.direction] * gen::props::amethyst_cluster::kFacingStride +
                                           (wet ? 0 : 1));
        }
        case block_flag::kPlaceLamp:  // RedstoneLampBlock: lit if a signal arrives
            return static_cast<BlockState>(gen::props::redstone_lamp::kFirst + (has_neighbour_signal(at) ? 0 : 1));
        case block_flag::kPlaceConcretePowder:  // ConcretePowderBlock.shouldSolidify: concrete in water, or beside it
            return world::holds_water(state_for_client(at)) || touches_water(at) ? block.alt[0] : block.default_state;
        case block_flag::kPlaceGate:
        case block_flag::kPlaceTrapdoor:
        case block_flag::kPlaceDoor: return openable_for_placement(pi, u, block, kind, at, replacing_clicked);
        case block_flag::kPlaceDoublePlant:
        case block_flag::kPlaceDripleaf: return double_plant_for_placement(pi, block, kind, at);
        case block_flag::kPlaceBed: return bed_for_placement(pi, block);
        case block_flag::kPlaceFarmland:  // FarmlandBlock / PathBlock.getStateForPlacement: dirt where it cannot stay
            return can_survive(block.default_state, at) ? block.default_state : block.alt[0];
        case block_flag::kPlaceHead:
        case block_flag::kPlaceBanner:
            return decor_for_placement(pi, u, block, kind, at, replacing_clicked);     // server/blocks/heads.cpp
        case block_flag::kPlaceTurtleEgg: return turtle_egg_for_placement(block, at);  // server/blocks/eggs.cpp
        case block_flag::kPlaceShelfMushroom:
        case block_flag::kPlaceLadder:
        case block_flag::kPlaceSnowLayer:
        case block_flag::kPlaceMultiface:
        case block_flag::kPlaceMossyCarpet:
        case block_flag::kPlaceScaffolding: return attached_for_placement(pi, u, block, kind, at, replacing_clicked);
        case block_flag::kPlaceEndPortalFrame:  // EndPortalFrameBlock: turned to who places it, without an eye
            return static_cast<BlockState>(block.first_state + gen::props::end_portal_frame::kEyeStride +
                                           (world::opposite(placer_looks(pi)) - world::kNorth) *
                                               gen::props::end_portal_frame::kFacingStride);
        case block_flag::kPlaceWet:  // the default state, wet in a source of water
            return static_cast<BlockState>(block.default_state -
                                           (world::holds_water_source(state_for_client(at)) ? block.wet_stride : 0));
        case block_flag::kPlaceCandle: return candle_for_placement(block, at);
        case block_flag::kPlaceCocoa: {  // CocoaBlock: on the first side its player looks at that holds it
            u32 dirs[6];
            placement_directions(pi, u.direction, replacing_clicked, dirs);
            for (const u32 dir : dirs) {
                if (dir < world::kNorth) continue;
                const BlockState s = static_cast<BlockState>(block.first_state + (dir - world::kNorth));
                if (can_survive(s, at)) return s;
            }
            return world::Section::kNoState;
        }
        case block_flag::kPlaceVine: return vine_for_placement(pi, u, block, at, replacing_clicked);
        case block_flag::kPlaceBamboo: return bamboo_for_placement(at);
        case block_flag::kPlaceChorusPlant: return chorus_plant_at(at);
        case block_flag::kPlaceLeaves: return leaves_for_placement(block, at);
        case block_flag::kPlacePropagule: return propagule_for_placement(block, at);
        case block_flag::kPlaceCoral:
        case block_flag::kPlaceCoralFan: return coral_for_placement(pi, u, block, kind, at, replacing_clicked);
        case block_flag::kPlaceSeagrass:  // SeagrassBlock: only in water that fills its place
            return (world::state::kHolds[state_for_client(at)] & world::state::kFullWater) ? block.default_state
                                                                                           : world::Section::kNoState;
        case block_flag::kPlaceSeaPickle: return sea_pickle_for_placement(block, at);
        case block_flag::kPlaceCoralBlock:
        case block_flag::kPlaceDefault: return block.default_state;                       // Block.getStateForPlacement
        default: return shaped_for_placement(pi, u, block, kind, at, replacing_clicked);  // server/blocks/block_shapes.cpp
    }
}

// ---------------------------------------------------------------------------- picking

// handlePickItemFromBlock + tryPickItem: the middle click. Since 26.x the client only names the
// block; the server finds its item, brings it into the hand - selecting the hotbar slot that has
// it, fetching it from further back, or (creative) making one - and tells the client.
void Game::on_pick_block(u32 pi, const sb::PickItemFromBlock& pk) {
    Player& p = players_[pi];
    const BlockPos pos = pk.pos;
    if (!within_reach(pi, pos) || pos.y < world_.min_y() || pos.y > world_.max_y()) return;  // Level.isLoaded
    const u32 block_id = world::block_of(world_.block(pos.x, pos.y, pos.z));
    const world::BlockInfo& block = world::block_info(block_id);
    // (What a stack of a banner, a pot, a statue is made of is read and copied with every click.)
    if (const world::BlockEntityRef* be =
            block.block_entity != gen::kNoBlockEntity ? world_.block_entity(pos.x, pos.y, pos.z) : nullptr;
        be && !admit_copy(p, kept_bytes(*be, block.kind)))
        return;
    // BlockBehaviour.getCloneItemStack is `new ItemStack(asItem())`; the blocks that answer
    // otherwise (crops, potted plants, banners...) cannot be in the world yet.
    // TallSeagrassBlock.getCloneItemStack: "new ItemStack(Blocks.SEAGRASS)" - it has no item of its own.
    if (block.kind == gen::block_kind::kTallSeagrass) return pick_item(pi, ItemStack(gen::item::kSeagrass, 1));
    // What grows (server/blocks/growers.cpp): a body gives its head's item (GrowingPlantBodyBlock), the shoot the bamboo;
    // cave vines and the berry bush name the berries, which are their item.
    if (block.kind == gen::block_kind::kGrowBody) return pick_item(pi, ItemStack(world::block_info_of(block.alt[0]).item, 1));
    if (block.kind == gen::block_kind::kBambooSapling) return pick_item(pi, ItemStack(gen::item::kBamboo, 1));
    // FlowerPotBlock.getCloneItemStack: what is in the pot; of an empty one, the pot.
    if (block.kind == gen::block_kind::kFlowerPot) return pick_item(pi, ItemStack(block.alt[0] ? block.alt[0] : block.item, 1));
    // PistonHeadBlock.getCloneItemStack: the piston it is the head of. (A block on its way gives nothing: MovingPistonBlock's.)
    if (block.kind == gen::block_kind::kPistonHead)
        return pick_item(pi, ItemStack((world_.block(pos.x, pos.y, pos.z) - block.first_state) % 2 ? gen::item::kStickyPiston
                                                                                                   : gen::item::kPiston,
                                       1));
    if (block.kind == gen::block_kind::kMovingPiston) return;
    // NetherPortalBlock, EndPortalBlock, EndGatewayBlock.getCloneItemStack: "ItemStack.EMPTY".
    if (block.kind == gen::block_kind::kNetherPortal || block.kind == gen::block_kind::kEndPortal ||
        block.kind == gen::block_kind::kEndGateway)
        return;
    // CandleCakeBlock.getCloneItemStack: "new ItemStack(Blocks.CAKE)".
    if (block.kind == gen::block_kind::kCandleCake) return pick_item(pi, ItemStack(gen::item::kCake, 1));
    // AbstractBannerBlock.getCloneItemStack: the banner with its patterns and its name (server/blocks/heads.cpp).
    if (banner_kind(block.kind)) return pick_item(pi, banner_item(pos));
    // DecoratedPotBlock.getCloneItemStack: the pot with its sherds (server/blocks/decorated_pots.cpp).
    if (block.kind == gen::block_kind::kDecoratedPot) return pick_item(pi, pot_item(pos));
    // CopperGolemStatueBlock.getCloneItemStack: the statue with what its block entity has, in its pose
    // (server/blocks/statues.cpp).
    if (block.kind == gen::block_kind::kGolemStatue) return pick_item(pi, statue_item(pos, world_.block(pos.x, pos.y, pos.z)));
    // BeehiveBlock.getCloneItemStack: the block - with its honey (BLOCK_STATE) for a creative player who asks for its data.
    // (addBlockDataToItem, the block entity's own data with it: not here.)
    if (block.kind == gen::block_kind::kBeehive) {
        ItemStack stack(block.item, 1);
        if (pk.include_data && p.instabuild()) copy_block_state(stack, world_.block(pos.x, pos.y, pos.z), 1);
        return pick_item(pi, stack);
    }
    // TestBlock.getCloneItemStack -> setModeOnStack: the test block in its mode (BLOCK_STATE).
    if (block.kind == gen::block_kind::kTestBlock) {
        ItemStack stack(block.item, 1);
        copy_block_state(stack, world_.block(pos.x, pos.y, pos.z), 0);
        return pick_item(pi, stack);
    }
    if ((block.flags & block_flag::kCustomClone) && block.kind != gen::block_kind::kGrowHead &&
        block.kind != gen::block_kind::kBerryBush) {
        LOG_DEBUG("%s: picking %.*s is not implemented yet", p.name.c_str(), static_cast<int>(world::block_name(block_id).size()),
                  world::block_name(block_id).data());
        return;
    }
    if (block.item == 0) return;  // air, and what has no item: an empty stack, nothing to pick
    // (With ctrl a creative player also gets the block entity's data: not here.)
    pick_item(pi, ItemStack(block.item, 1));
}

// handlePickItemFromEntity + Entity.getPickResult: the middle click on an entity. A mob gives its
// spawn egg (Mob.getPickResult: SpawnEggItem.byId; a mob that has none, nothing), an armor stand
// its item, an end crystal its own, what hangs its own (Game::picked_hung), a boat the one it drops (AbstractBoat.getPickResult:
// "new ItemStack(dropItem.get())" - without its name), a cart its own (cart_pick), a leash knot a lead. (With ctrl an operator
// would be shown the profile of a player it picked, FetchProfileCommand.printForAvatar: not here.)
void Game::on_pick_entity(u32 pi, const sb::PickItemFromEntity& pk) {
    // Level.getEntityOrPart. (EnderDragonPart.getPickResult: "parentMob.getPickResult()".)
    u32 part = kNone, row = named_by(pi, pk.id);
    if (row == kNone && (row = part_named_by(pi, pk.id, part)) == kNone) return;
    const u32 type = ents_.type[row];
    if (UNLIKELY(hangs(row))) {
        if (within_entity_reach(pi, row, 3.0)) pick_item(pi, picked_hung(row));
        return;
    }
    const u32 item = entity_type::kInfo[type].mob       ? world::spawn_egg_of(type)
                     : type == entity_type::kArmorStand ? gen::item::kArmorStand
                     : type == entity_type::kEndCrystal ? gen::item::kEndCrystal
                     : type == entity_type::kLeashKnot  ? gen::item::kLead
                     : entity::is_boat(type)            ? vehicle_item(type)
                     : entity::is_cart(type)            ? cart_pick(type)
                                                        : 0;
    if (item == 0) return;
    // Player.isWithinEntityInteractionRange(entity, 3.0): from the eyes to its box, within the
    // entity interaction range (3, and 2 more in creative: ServerPlayer's
    // CREATIVE_ENTITY_INTERACTION_RANGE_MODIFIER) and 3 more.
    if (!within_entity_reach(pi, part == kNone ? box_of(row) : dragon_part_box(row, part), 3.0)) return;
    pick_item(pi, ItemStack(item, 1));
}

// Player.isWithinEntityInteractionRange(entity, buffer): from the eyes to the entity's box.
bool Game::within_entity_reach(u32 pi, const world::Aabb& box, double buffer) const {
    const double eye[3] = {ents_.x[pi], eye_y(pi), ents_.z[pi]};
    double d2 = 0;
    for (u32 a = 0; a < 3; ++a) {
        const double d = std::max(std::max(box.min[a] - eye[a], eye[a] - box.max[a]), 0.0);
        d2 += d * d;
    }
    const double range = entity_reach(pi) + buffer;
    return d2 < range * range;
}

// tryPickItem: the stack into the hand - selecting the hotbar slot that has it, fetching it from
// further back, or (creative) making one - and the client told.
void Game::pick_item(u32 pi, const ItemStack& stack) {
    Player& p = players_[pi];
    p.menu.pick(stack, p.instabuild());
    send(pi, cb::SetHeldSlot{p.menu.inv.selected});
    tell_menu(pi);
    dirty_[pi] |= kEquipDirty;
}

// ---------------------------------------------------------------------------- broadcast

// ChunkHolder.broadcastBlockEntityIfNeeded: what the block entity at a block shows, if it shows something (a sign's text),
// into scratch_, for those in viewers_ - or it is owed them, and told once they have been told of the blocks (settle_debts).
void Game::tell_block_entity(BlockPos at) {
    cb::BlockEntityData shows;
    if (!block_entity_shows(at, shows)) return;
    world::BlockEntityTag& t = *world_.shown_tag(at.x, at.y, at.z);
    entity::Purses& purses = tracker_.purses();
    const bool owed = t.debt != 0 && purses.find(t.debt - 1, pack_block_pos(at.x, at.y, at.z), entity::Purses::kTag);
    if (LIKELY(!owed && t.len <= entity::Tracker::kHeavyBytes) &&
        LIKELY(purses.pay(tracker_.purse_of(t.by, at.x >> 4, at.z >> 4, false), entity::Purses::copies(t.len, viewers_.size()))))
        return write_shown(shows);
    owe_tag(t, at);
}

// ...as a packet, onto scratch_. (Noise of more than a frame holds: a block entity that shows nothing.)
void Game::write_shown(const cb::BlockEntityData& shows) {
    static constexpr u8 kNothing[] = {nbt::kCompound, nbt::kEnd};
    if (LIKELY(try_write_packet(scratch_, s_.compression_threshold, shows))) return;
    write_packet(scratch_, s_.compression_threshold, cb::BlockEntityData{shows.x, shows.y, shows.z, shows.type, kNothing});
}

// The tag of a block entity is owed: to everyone who sees it, or to one (its seat).
void Game::owe_tag(world::BlockEntityTag& t, BlockPos at, u32 seat) {
    entity::Purses& purses = tracker_.purses();
    const i32 cx = at.x >> 4, cz = at.z >> 4;
    const u32 payer = tracker_.purse_of(t.by, cx, cz, t.len > entity::Tracker::kHeavyBytes);
    t.debt =
        1 + purses.owe(t.debt - 1,
                       {pack_block_pos(at.x, at.y, at.z), entity::Purses::kTag, t.len, payer, purses.ground(cx, cz, true)}, seat);
}

// What found no room in the packet of a chunk that a player has just been sent (world::TagCut) comes behind it, each tag in a
// packet of its own: the sign it drew blank is written on by and by.
void Game::owe_cut_tags(u32 pi, world::Chunk& c) {
    world::TagCut cut = c.frame_cut;
    for (u32 i = 0; i < c.block_entity_count; ++i) {
        const world::BlockEntityRef& be = c.block_entities[i];
        world::BlockEntityTag& t = c.block_entity_tags[i];
        if (t.len <= 2 || cut.takes(t.len) || be.type == gen::block_entity_type::kPiston) continue;
        owe_tag(t, {c.x * 16 + (be.xz >> 4), be.y, c.z * 16 + (be.xz & 15)}, ents_.slot[pi]);
    }
}

// The block entity at a block is about to go: nobody is owed what it showed any more.
void Game::tag_goes(BlockPos at) {
    const world::BlockEntityTag* t = world_.shown_tag(at.x, at.y, at.z);
    if (LIKELY(!t || t->debt == 0)) return;
    entity::Purses& purses = tracker_.purses();
    if (purses.find(t->debt - 1, pack_block_pos(at.x, at.y, at.z), entity::Purses::kTag)) purses.forgive(t->debt - 1);
}

i64 Game::tell_owed_tag(entity::Purses::Debt& d, i64 most) {
    const BlockPos at = unpack_block_pos(d.what);
    world::BlockEntityTag* const t = world_.shown_tag(at.x, at.y, at.z);
    viewers_.clear();
    // (Its chunk may have left and come back meanwhile: then this is owed nobody.)
    if (t && t->debt != 0 && tracker_.purses().find(t->debt - 1, d.what, d.part) == &d) {
        find_viewers(at.x >> 4, at.z >> 4, false);
        std::erase_if(viewers_, [&](u32 pi) { return !d.owes(ents_.slot[pi]); });
    }
    if (viewers_.empty()) {  // (who comes later has it in the chunk's packet)
        d.done = true;
        return 0;
    }
    if (std::exchange(t->changed, false)) d.framed.clear();
    i64 spent = 0;
    std::span<const u8> packets(d.framed);
    if (packets.empty()) {
        scratch_.clear();
        if (cb::BlockEntityData shows; block_entity_shows(at, shows)) write_shown(shows);
        packets = {scratch_.data, scratch_.len};
        spent = static_cast<i64>(entity::Purses::framing(t->len));
    }
    return spent + tracker_.purses().hand_out(d, viewers_, ents_.slot, packets, most - spent, out_.data());
}

// What is owed of names, stacks and block entities is told, as far as whoever has to pay for it and this tick go
// (entity/purses.hpp): behind the blocks that changed, and once more at the end of the loop, of what came since.
void Game::settle_debts() {
    entity::Purses& purses = tracker_.purses();
    if (LIKELY(!purses.waiting())) return;
    purses.settle([&](entity::Purses::Debt& d, i64 most) {
        return d.part == entity::Purses::kTag ? tell_owed_tag(d, most) : tracker_.tell_owed(d, most, out_.data());
    });
}

// ChunkHolder.broadcastChanges for every changed chunk. Each packet is serialized once and copied
// to its readers. (The block-change acknowledgements follow in tick_players.)
void Game::broadcast_changes() {
    world_.update_light();
    const i32 threshold = s_.compression_threshold;

    // Light first. Only players who have the chunk on the edge of their view are sent light: the
    // others have all its neighbours and their client recomputes the same values from the block
    // change itself.
    for (world::Chunk* c : world_.light_changes()) {
        if (!(c->sky_changed | c->block_changed) && LIKELY(!c->tall())) continue;
        find_viewers(c->x, c->z, true);
        if (border_.empty()) continue;
        scratch_.clear();
        if (LIKELY(!c->tall()))
            world::write_light_update(scratch_, threshold, *c, c->sky_changed, c->block_changed);
        else
            world::write_light_update_tall(scratch_, threshold, *c);  // (nothing, where no light of it has changed)
        for (u32 pi : border_) out(pi).append(scratch_.data, scratch_.len);
    }

    const auto& changes = world_.block_changes();
    const i32 min_section = world_.min_y() >> 4;
    for (usize i = 0; i < changes.size();) {
        world::Chunk* c = changes[i].chunk;
        usize end = i;
        while (end < changes.size() && changes[end].chunk == c) ++end;
        find_viewers(c->x, c->z, false);
        if (!viewers_.empty()) {
            scratch_.clear();
            for (usize j = i; j < end;) {
                usize k = j;
                while (k < end && changes[k].section == changes[j].section) ++k;
                const world::Section& sec = c->sections[changes[j].section];
                const i32 sy = min_section + changes[j].section;
                const auto state_at = [&](u16 pos) {  // pos = x<<8 | z<<4 | y
                    return sec.get(world::Section::index(pos >> 8, pos & 15u, (pos >> 4) & 15u));
                };
                // Behind a block's update, what its block entity shows.
                const auto block_entity_data = [&](u16 pos) {
                    if (UNLIKELY(c->block_entity_tags != nullptr))
                        tell_block_entity({c->x * 16 + (pos >> 8), sy * 16 + (pos & 15), c->z * 16 + ((pos >> 4) & 15)});
                };
                if (k - j == 1) {
                    const u16 pos = changes[j].pos;
                    write_packet(scratch_, threshold,
                                 cb::BlockUpdate{c->x * 16 + (pos >> 8), sy * 16 + (pos & 15), c->z * 16 + ((pos >> 4) & 15),
                                                 state_at(pos)});
                    block_entity_data(pos);
                } else {
                    update_pos_.clear();
                    update_state_.clear();
                    for (usize m = j; m < k; ++m) {
                        update_pos_.push_back(changes[m].pos);
                        update_state_.push_back(state_at(changes[m].pos));
                    }
                    write_packet(scratch_, threshold, cb::SectionBlocksUpdate{c->x, sy, c->z, update_pos_, update_state_});
                    for (usize m = j; m < k; ++m) block_entity_data(changes[m].pos);
                }
                j = k;
            }
            for (u32 pi : viewers_) out(pi).append(scratch_.data, scratch_.len);
        }
        i = end;
    }
    world_.end_tick();
}

}  // namespace server
