// SPDX-License-Identifier: GPL-3.0-or-later
// Suspicious sand and gravel, and the brush that brings out what they hold.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   BrushableBlock (tick; onPlace and updateShape are server/blocks/block_updates.cpp's, onBrokenAfterFall
//   server/blocks/falling.cpp's), BrushableBlockEntity (brush, unpackLootTable, brushingCompleted, dropContent, checkReset,
//   getCompletionState, getUpdateTag), BrushItem (useOn, onUseTick, calculateHitResult), ProjectileUtil.getHitResultOnViewVector
//
// The block entity is a Gadget whose kept tag has what BrushableBlockEntity saves - `LootTable` and `LootTableSeed`,
// or `item` - beside its components (server/save/saved_tags.cpp reads and writes them). What it is while it is brushed -
// how often, from which side, until when - nothing saves, in vanilla or here: an entry of Game::brushings_, which
// is there from the first stroke until the block has settled again.
//
// What is NOT here:
//   * the dust (BrushItem.spawnDustParticles): Level.addParticle is the client's, which makes its own;
//   * a spectator in the brush's way (it is looked through);
//   * `hit_direction` of a tag that is loaded: a side is the first stroke's.
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace st = world::state;

namespace {

constexpr i32 kUseTicks = 200;       // BrushItem.USE_DURATION
constexpr i32 kStrokeEvery = 10;     // ANIMATION_DURATION: a stroke on the fifth tick of every ten
constexpr u64 kCooldown = 10;        // BrushableBlockEntity.BRUSH_COOLDOWN_TICKS
constexpr u64 kResetAfter = 40;      // BRUSH_RESET_TICKS: left alone that long, it settles again...
constexpr u64 kResetEvery = 4;       // ...two strokes every four ticks
constexpr i32 kStrokesToBreak = 10;  // REQUIRED_BRUSHES_TO_BREAK
constexpr i32 kTickDelay = 2;        // BrushableBlock.TICK_DELAY
constexpr u32 kBrushedOut = 3008;    // LevelEvent.PARTICLES_AND_SOUND_BRUSH_BLOCK_COMPLETE

// BrushableBlockEntity.getCompletionState: the block's `dusted`.
u32 completion(i32 count) { return count == 0 ? 0 : count < 3 ? 1 : count < 6 ? 2 : 3; }

}  // namespace

Game::Brushing* Game::brushing_of(u32 gadget, bool make) {
    for (Brushing& b : brushings_)
        if (b.gadget == gadget) return &b;
    if (!make) return nullptr;
    brushings_.push_back({gadget});
    return &brushings_.back();
}

void Game::brushable_freed(u32 gadget) {
    std::erase_if(brushings_, [&](const Brushing& b) { return b.gadget == gadget; });
}

// The stack a brushable block holds (BrushableBlockEntity.item); none while it still names its table.
ItemStack Game::brushable_item(u32 keep) const {
    nbt::Doc doc;
    ItemStack stack;
    if (const nbt::Tag held = kept_entry(keep, "item", doc); held.type == nbt::kCompound) item::stack_from_nbt(held, stack, true);
    return stack;
}

// ...and that stack set: its tag names no table from now on ("this.lootTable = null").
void Game::set_brushable_item(u32 gadget, const ItemStack& stack) {
    Gadget& g = gadgets_[gadget];
    base::ByteBuf rest;
    nbt::Writer w(rest);
    w.root(nbt::kCompound);
    u32 entries = 0;
    nbt::Doc doc;
    if (g.keep != kNone && doc.parse(opaque_[g.keep], nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) {
        for (const nbt::Tag e : doc.root().entries()) {
            if (e.name() == "LootTable" || e.name() == "LootTableSeed" || e.name() == "item") continue;
            w.put_raw(e.name(), e.type, e.bytes());
            ++entries;
        }
    }
    if (!stack.empty()) {
        w.begin_compound("item");
        item::stack_to_nbt(stack, w);
        w.end_compound();
        ++entries;
    }
    w.end_compound();
    drop_kept(g.keep);
    if (entries) g.keep = keep_tag({rest.data, rest.len});
    world_.mark_dirty(g.x, g.z);
}

// BrushableBlockEntity.getUpdateTag: the side it is brushed from, while it is, and the stack it holds once its
// table was drawn from - which lies with the chunk, for its packet and for every change of the block.
void Game::show_brushable(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    if (const Brushing* b = brushing_of(ref->data, false); b && b->hit_direction >= 0)
        w.put_byte("hit_direction", b->hit_direction);  // Direction.LEGACY_ID_CODEC: a byte
    if (const ItemStack held = brushable_item(gadgets_[ref->data].keep); !held.empty()) {
        w.begin_compound("item");
        item::stack_to_nbt(held, w);
        w.end_compound();
    }
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// BrushableBlockEntity.unpackLootTable: the one stack its table makes - of its seed, or of the world's sequence -
// is what it holds from now on. (`by`: the player who brushes it.)
void Game::unpack_brushable(u32 gadget, BlockPos pos, u32 by, const ItemStack& brush) {
    nbt::Doc doc;
    const nbt::Tag named = kept_entry(gadgets_[gadget].keep, "LootTable", doc);
    if (named.type != nbt::kString) return;
    const std::string name = nbt::to_utf8(named.str());
    const nbt::Tag seeded = doc.root().get("LootTableSeed");
    const i64 seed = seeded.numeric() ? seeded.as_long() : 0;
    if (Criteria::heard(*this, by, trigger::kPlayerGeneratesContainerLoot))
        Criteria::player_generates_container_loot(*this, by, name.find(':') == std::string::npos ? "minecraft:" + name : name);
    ItemStack made;
    loot::Params given;  // ORIGIN, "withLuck(user.getLuck())", THIS_ENTITY who brushes, TOOL the brush
    given.middle_of(pos);
    given.self = by, given.luck = luck_of(by), given.tool = &brush;
    fill_loot(name, seed, given, &made, nullptr, nullptr, 1, true);
    set_brushable_item(gadget, made);
}

// BrushableBlock.tick: it settles (checkReset), and with nothing under it it falls - and is gone where it lands
// (FallingBlockEntity.disableDrop), what it held with it.
void Game::tick_brushable(BlockState state, BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (Brushing* b = ref && !(ref->data & kOpaqueBlockEntity) ? brushing_of(ref->data, false) : nullptr) {
        // BrushableBlockEntity.checkReset
        const u32 gadget = ref->data;
        if (b->count != 0 && time_ >= b->resets_at) {
            const u32 before = completion(b->count);
            b->count = std::max(0, b->count - 2);
            b->resets_at = time_ + kResetEvery;
            if (const u32 now = completion(b->count); before != now) {
                show_brushable(pos);
                set_block(pos, static_cast<BlockState>(world::block_info_of(state).first_state + now));
            }
        }
        // (The block's change may have set anything off: the entry is looked for again.)
        b = brushing_of(gadget, false);
        if (b && b->count == 0) {
            brushable_freed(gadget);
            if (const world::BlockEntityRef* now = world_.block_entity(pos.x, pos.y, pos.z); now && now->data == gadget)
                show_brushable(pos);  // (what a chunk's packet says of it from now on: no side)
        } else if (b) {
            schedule_tick(pos, state, kTickDelay);
        }
    }
    if (!(st::kHooks[state_for_client({pos.x, pos.y - 1, pos.z})] & st::kFallThrough) || pos.y < world_.min_y()) return;
    if (const u32 slot = fall(pos, state); slot != kNone) falling_[slot].cancel_drop = true;
}

// BrushableBlockEntity.brush: one stroke, from the side `direction` - no oftener than every ten ticks. The third
// and the sixth show (`dusted`); the tenth brings the stack out, and the block is what it turns into. True then.
bool Game::brush_block(u32 pi, BlockPos pos, u32 direction, const ItemStack& brush) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return false;
    const u32 gadget = ref->data;
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const BlockInfo& info = world::block_info_of(state);
    Brushing* b = brushing_of(gadget, true);
    if (b->hit_direction < 0) b->hit_direction = static_cast<i8>(direction);
    b->resets_at = time_ + kResetAfter;
    if (time_ < b->cooldown_end) return false;
    b->cooldown_end = time_ + kCooldown;
    unpack_brushable(gadget, pos, pi, brush);
    const u32 before = completion(b->count);
    if (++b->count >= kStrokesToBreak) {
        // brushingCompleted: dropContent - what it holds lies before the side it was brushed from, still, to be
        // picked up at once - then it is seen and heard to give, and is sand again.
        const u32 side = static_cast<u32>(b->hit_direction);
        if (ItemStack held = brushable_item(gadgets_[gadget].keep); !held.empty()) {
            const BlockPos at{pos.x + world::kStepX[side], pos.y + world::kStepY[side], pos.z + world::kStepZ[side]};
            // "item.split(level.getRandom().nextInt(21) + 10)": so many of it at the most - the rest is nobody's.
            const u32 most = 10 + static_cast<u32>(random() % 21);
            // (EntityTypes.ITEM is a quarter of a block wide and high: the middle of the block, an eighth above it.)
            spawn_item(held.split(most), at.x + 0.5, at.y + 0.5 + static_cast<double>(0.25f / 2.0f), at.z + 0.5, 0.0, 0.0, 0.0,
                       0);
            set_brushable_item(gadget, {});
        }
        level_event(kBrushedOut, pos, static_cast<i32>(state));
        set_block(pos, info.alt[0]);
        return true;
    }
    schedule_tick(pos, state, kTickDelay);
    if (const u32 now = completion(b->count); before != now) {
        show_brushable(pos);
        set_block(pos, static_cast<BlockState>(info.first_state + now));
    }
    return false;
}

// BrushItem.calculateHitResult is a block: ProjectileUtil.getHitResultOnViewVector(player, CAN_BE_PICKED,
// blockInteractionRange) - along the look, as far as the hand reaches, the first block whose collision shape is
// in the way, with nothing that can be picked nearer than it.
bool Game::brush_hit(u32 pi, world::ClipHit& hit) {
    double view[3];
    look_of(pi, ents_.yaw[pi], view);
    const double reach = block_reach(pi);
    const double from[3] = {ents_.x[pi], eye_y(pi), ents_.z[pi]};
    double to[3] = {from[0] + view[0] * reach, from[1] + view[1] * reach, from[2] + view[2] * reach};
    hit = world::clip_to_border(world_, from, to);
    if (hit.hit) to[0] = hit.at[0], to[1] = hit.at[1], to[2] = hit.at[2];
    // getEntityHitResult(level, source, from, to, "source.getBoundingBox().expandTowards(delta).inflate(1)", matching, 0): what
    // the way to there enters - by "entity.getBoundingBox().inflate(entityMargin)", which is the box itself, and by AABB.clip,
    // which finds no way into a box from inside it: what its holder stands in is in nobody's way.
    const world::Aabb area =
        world::inflated(world::expand_towards(box_of(pi), view[0] * reach, view[1] * reach, view[2] * reach), 1.0, 1.0, 1.0);
    std::vector<u32> rows;
    pickable_in(area, rows);
    // CAN_BE_PICKED: "entity.isPickable()", and nobody who watches - of an armor stand that is a marker no, and of a dragon no.
    const auto can_be_picked = [&](u32 row) {
        if (row < players_.size()) return !players_[row].spectator();
        const entity::Cold* cold = ents_.cold(row);
        return entity_type::kInfo[ents_.type[row]].pickable &&
               !(ents_.type[row] == entity_type::kArmorStand && cold && (cold->bits & entity::cold::kMarker));
    };
    for (const u32 row : rows) {
        if (row == pi || !can_be_picked(row)) continue;
        double at[3];
        // (What it sits on and who sits there with it are in its way like anybody else: this getEntityHitResult asks no
        // getRootVehicle, as the one does by which a client finds what it hits.)
        if (world::clip_box(box_of(row), from, to, at)) return false;
    }
    // ...and a dragon where a part of it is.
    bool part = false;
    parts_in(area, [&](u32 row, u32 which) {
        double at[3];
        part |= world::clip_box(dragon_part_box(row, which), from, to, at);
    });
    return hit.hit && !part;
}

// BrushItem.useOn: held to the block its holder looks at - "player.startUsingItem(hand)" - and CONSUME whatever
// it looks at: no arm swings.
Game::Used Game::use_brush(u32 pi, u32 hand) {
    world::ClipHit hit;
    if (brush_hit(pi, hit)) start_using(pi, hand, static_cast<u32>(kUseTicks));
    return Used::kConsume;
}

// BrushItem.onUseTick: with no block before it any more it is put down (releaseUsingItem); on the fifth tick of
// every ten the block is brushed - heard by the others, as the block says it sounds - and a stroke that brings
// the stack out wears the brush.
void Game::brush_tick(u32 pi, u32 hand, i32 remaining) {
    world::ClipHit hit;
    if (remaining < 0 || !brush_hit(pi, hit)) return release_using(pi);
    const i32 elapsed = kUseTicks - remaining + 1;
    if (elapsed % kStrokeEvery != 5) return;
    const BlockPos pos{hit.x, hit.y, hit.z};
    const BlockInfo& info = world::block_info_of(world_.block(pos.x, pos.y, pos.z));
    const bool brushable = info.kind == block_kind::kBrushable;
    play_sound(brushable ? info.alt[1] : gen::sound::kItemBrushBrushingGeneric, cb::Sound::kSourceBlocks, pos.x + 0.5,
               pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f, pi);
    if (!brushable) return;
    const auto& its = players_[pi].menu.inv;
    const ItemStack brush = hand == 0 ? its.selected_item() : its.items[inv::kOffhand];
    if (brush_block(pi, pos, hit.face, brush)) hurt_and_break(pi, hand, 1);
}

}  // namespace server
