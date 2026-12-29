// SPDX-License-Identifier: GPL-3.0-or-later
// What a chunk holds of the game's, as bytes: its block entities and the entities that stand in
// it. world::Dimension stores the two parts with the chunk and hands them back when the chunk
// returns (world/chunk_io.hpp); what is in them is decided here.
//
// Written with the wire's own primitives (big-endian, VarInts) and read with proto::Reader:
//
//   block entities   u8 version (9; 8 is without what follows; 7 has a crafter's ticks in a u8; 6 has no kind 10;
//                      5 none past 8; each older one is the same without its last kind), be16 the data version
//                      whose numbers these are (record::Of), VarInt count, then per block entity
//                      u8 xz (x << 4 | z in the chunk), i16 y, VarInt block_entity_type, u8 kind
//                      kind 0 kept:    VarInt n + n bytes - the tag it came with (an import, a feature
//                                      that filled it in), as nbt::Doc::write left it; n = 0 for one
//                                      generation only knew to be there. Listed for clients, never opened
//                      kind 1 chest:   27 stacks, then a kept tag (VarInt n + bytes, n = 0: none).
//                                      A barrel's too: which it is, its block says - and a dropper's, a
//                                      dispenser's and a shelf's (whose `align_items_to_bottom` is in the kept tag)
//                      kind 2 furnace: 3 stacks, i32 lit remaining, lit total, cooking, cooking
//                                      total, then a kept tag (version 1: its fuel's speed was 1)
//                      kind 3 furnace: the same with a float after the four numbers: the speed
//                                      of the fuel that was lit last. Of a furnace, a smoker or
//                                      a blast furnace: which it is, its block says
//                      kind 4 sign:    u8 flags (1 waxed, 2 allow_op_features), its front text and its
//                                      back text (VarInt n + n bytes each: SignText.STREAM_CODEC, n = 0
//                                      for an empty side), then a kept tag. Of any of the four signs
//                      kind 5 conduit: u8 hunting, and if so the uuid of whom; then a kept tag
//                      kind 6 gadget:  i32 - a comparator's output, nothing of a daylight detector, a head or a
//                                      banner - then a kept tag (a head's and a banner's own entries are in it)
//                      kind 8 machine: a chest's stacks, then i32 a hopper's cooldown, u16 the slots of a crafter that are
//                                      shut, i32 the ticks its crafting still shows, u8 held by a signal; then a kept tag
//                      kind 7 moving:  VarInt the block state a piston is moving, u8 the piston's direction,
//                                      u8 flags (1 extending, 2 the piston's own part), float progress
//                      kind 9 catalyst: a kept tag, then u8 n and the n charges that spread from a sculk catalyst
//                                      (SculkSpreader.ChargeCursor): i32 x, y, z, u16 charge, u8 decay delay,
//                                      i32 update delay, u8 the faces it came by (a bit a Direction; 0xFF: none yet)
//   entities         u8 version (9; 8 is without what follows; 7 has nobody's riders, 6 an item's health in an i8,
//                      5 no kind 6, 4 no kind 5, 3 no attributes, 2 no tag behind a record either, 1 no kind 4),
//                      be16 the data version, then until the end a record - of what rides nothing - and behind it
//                      VarInt n and n times VarInt whom it sits on (0: that one, i: the i-th of these, who came
//                      before it) and the record of who does: everybody on it and on those, but players.
//                      A record:
//                      u8 kind, VarInt entity type, uuid, 3 doubles position, 3 doubles velocity,
//                      float yaw, pitch, head yaw (passed over: vanilla keeps none), u8 flags (1 on the ground,
//                      2 no gravity), double fall distance
//                      kind 1 item:    a stack, i16 age (-32768: it has none), i16 pickup delay (32767: never),
//                                      i16 health (ItemEntity.addAdditionalSaveData)
//                      kind 2 tnt:     i16 fuse
//                      kind 3 other:   nothing more
//                      kind 4 falling: VarInt block state, i32 time, u8 flags (1 DropItem, 2 CancelDrop)
//                      kind 5 orb:     i16 value, i32 count, i16 age, i16 health (ExperienceOrb.addAdditionalSaveData)
//                      kind 6 shot:    u8 flags (1 it has an owner, 2 it is clear of them, 4 it has had a tick; an
//                                      arrow's: 8 in the ground, 16 critical, 32 it knows the block it hit), the
//                                      owner's uuid if it has one, a stack (what it is shown or picked up as);
//                                      and of an arrow i16 life, u8 shake, u8 pickup, double damage, VarInt the
//                                      state of the block it hit, a stack (the weapon that shot it)
//                      then what a tag said of it (VarInt n + n bytes: a compound, n = 0 for nothing),
//                      and - of kind 3 - its attributes (VarInt n + n bytes: entity::Attributes::save)
//   a stack          as a client sends one (ItemStack.OPTIONAL_UNTRUSTED_STREAM_CODEC), and read
//                    by the same reader: a file is trusted no further than a client.
//
// What is kept of an entity is what vanilla keeps (Entity.saveWithoutId, ItemEntity,
// PrimedTnt / FallingBlockEntity.addAdditionalSaveData): where it is and how it moves, how far it
// has fallen, whether it stands; an item's age, pickup delay and health; a fuse; the block that
// is falling, for how long, and whether it drops (not where it began: vanilla does not either). What a tick works out again is
// not: the block it stands on, what it ran into, its place in the round of an item at rest. An entity comes back as vanilla's
// does - a new entity with its old state, ticked in full until it rests. Ids of items, types and components are those of the
// version that wrote them, and whoever reads one here asks what it is now (world/older.hpp: record::Of::old); so with every tag,
// which goes through nbt/upgrade (now_of).
#include <algorithm>
#include <cmath>

#include "base/log.hpp"
#include "nbt/upgrade/upgrade.hpp"
#include "server/game.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/save/persist.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace block_kind = proto::gen::block_kind;
namespace gp = proto::gen::physics;

namespace {

using namespace record;
namespace older = world::older;
using older::Kind;

// A tag that records of an older version have, as this version writes it: of a mob, of a block entity. `id`: what it is of, for
// the record says that beside it. `held` has it where it is another than it was.
std::span<const u8> now_of(const Of& of, nbt::upgrade::What what, std::string_view id, std::span<const u8> tag,
                           base::ByteBuf& held) {
    if (LIKELY(!of.old)) return tag;
    held.clear();
    return nbt::upgrade::in_bytes(what, id, tag, of.old->version(), held) ? std::span<const u8>{held.data, held.len} : tag;
}

u64 chunk_key(i32 cx, i32 cz) { return (static_cast<u64>(static_cast<u32>(cx)) << 32) | static_cast<u32>(cz); }
// "!EntityType.canSerialize()", of the four types whose builder says noSave(): no chunk keeps one.
bool never_saved(u32 type) {
    return type == entity_type::kLeashKnot || type == entity_type::kLightningBolt || type == entity_type::kPlayer ||
           type == entity_type::kFishingBobber;
}

}  // namespace

// ---------------------------------------------------------------------------- block entities

u32 Game::new_chest(BlockPos pos) {
    u32 data;
    if (!chest_free_.empty()) {
        data = chest_free_.back();
        chest_free_.pop_back();
    } else {
        data = static_cast<u32>(chests_.size());
        chests_.emplace_back();
    }
    chests_[data].alive = true;
    chests_[data].made = chests_made_++;
    chests_[data].x = pos.x, chests_[data].y = pos.y, chests_[data].z = pos.z;
    // A hopper's (its block stands already): it ticks, after the hoppers that were made before it.
    if (world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind == block_kind::kHopper) {
        chests_[data].hopper = true;
        hopper_order_.push_back(data);
    }
    // A crafter's: held by a signal if its block says so (CrafterBlock.newBlockEntity).
    if (const world::BlockState state = world_.block(pos.x, pos.y, pos.z);
        world::block_info_of(state).kind == block_kind::kCrafter) {
        chests_[data].crafter = true;
        chests_[data].triggered = (state - world::block_info_of(state).first_state) % 2 == 0;
        crafter_order_.push_back(data);
    }
    // A chiseled bookshelf's: no slot was touched yet (DEFAULT_LAST_INTERACTED_SLOT). A jukebox's, a campfire's: it ticks.
    const u32 kind = world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind;
    if (kind == block_kind::kChiseledBookshelf) chests_[data].num[Chest::kLastSlot] = -1;
    if (kind == block_kind::kJukebox) chests_[data].num[Chest::kPlaylist] = -1;  // (JukeboxBlockEntity.NO_PLAYLIST_POS)
    if (kind == block_kind::kJukebox || kind == block_kind::kCampfire || kind == block_kind::kBrewingStand) {
        chests_[data].ticker = kind == block_kind::kJukebox    ? Chest::kJukeboxTicker
                               : kind == block_kind::kCampfire ? Chest::kCampfireTicker
                                                               : Chest::kBrewingTicker;
        tickers_.push_back(data);
    }
    // A brewing stand's: the speed of a fuel it has not lit yet is one (DEFAULT_SPEED_MULTIPLIER).
    if (kind == block_kind::kBrewingStand) chests_[data].num[Chest::kBrewSpeed] = static_cast<i32>(std::bit_cast<u32>(1.0f));
    return data;
}

item::Cooker Game::cooker_of(u32 block_entity_type) {
    return block_entity_type == gen::block_entity_type::kSmoker         ? item::Cooker::kSmoking
           : block_entity_type == gen::block_entity_type::kBlastFurnace ? item::Cooker::kBlasting
                                                                        : item::Cooker::kSmelting;
}

u32 Game::new_furnace(BlockPos pos, item::Cooker type) {
    u32 data;
    if (!furnace_free_.empty()) {
        data = furnace_free_.back();
        furnace_free_.pop_back();
    } else {
        data = static_cast<u32>(furnaces_.size());
        furnaces_.emplace_back();
    }
    furnaces_[data].alive = true;
    furnaces_[data].x = pos.x, furnaces_[data].y = pos.y, furnaces_[data].z = pos.z;
    furnaces_[data].type = type;
    return data;
}

// The entry of a block entity that is gone goes back to its store. `kind`: its block's
// (block_kind), or anything for a kept one.
void Game::free_block_entity(u32 kind, u32 data) {
    const auto free_kept = [&](u32 index) {
        if (index == kNone) return;
        opaque_[index] = {};
        opaque_free_.push_back(index);
    };
    if (data & kOpaqueBlockEntity) return free_kept(data & ~kOpaqueBlockEntity);
    if (chest_kind(kind)) {
        free_kept(chests_[data].keep);
        if (chests_[data].hopper)  // (its place in the order ends with it; the pass that walks the list packs it)
            for (u32& entry : hopper_order_)
                if (entry == data) entry = kNone;
        if (chests_[data].crafter)
            for (u32& entry : crafter_order_)
                if (entry == data) entry = kNone;
        if (chests_[data].lid_ticking)  // (a shulker box whose lid was moving)
            for (u32& entry : lids_)
                if (entry == data) entry = kNone;
        if (chests_[data].ticker != Chest::kNoTicker)
            for (u32& entry : tickers_)
                if (entry == data) entry = kNone;
        chests_[data] = {};
        chest_free_.push_back(data);
    } else if (kind == block_kind::kFurnace) {
        free_kept(furnaces_[data].keep);
        furnaces_[data] = {};
        furnace_free_.push_back(data);
    } else if (sign_kind(kind)) {
        free_kept(signs_[data].keep);
        sign_editors_.end(signs_, data);  // (if somebody was writing on it)
        signs_[data] = {};
        sign_free_.push_back(data);
    } else if (kind == block_kind::kConduit) {
        free_kept(conduits_[data].keep);
        conduits_[data] = {};
        conduit_free_.push_back(data);
    } else if (gadget_kind(kind)) {
        if (kind == block_kind::kSculkCatalyst) catalyst_freed(data);  // (who hears for it, what spread from it)
        if (kind == block_kind::kBrushable) brushable_freed(data);     // (how far it was brushed)
        if (kind == block_kind::kBeacon) beacon_freed(data);           // (and heard to go out)
        if (kind == block_kind::kBell) bell_freed(data);
        if (kind == block_kind::kVault) vault_freed(data);
        if (kind == block_kind::kBeehive) hive_freed(data);
        if (kind == block_kind::kCommandBlock) command_block_freed(data);
        if (kind == block_kind::kSpawner) spawner_freed(data);
        if (kind == block_kind::kTrialSpawner) trial_spawner_freed(data);
        if (kind == block_kind::kEndGateway) gateway_freed(data);
        if (kind == block_kind::kCreakingHeart) heart_freed(data);
        if (ear_kind(kind)) ear_freed(data, kind);
        if (kind == block_kind::kPotentSulfur)  // (tick_geysers takes the entry out)
            for (u32& entry : geysers_)
                if (entry == data) entry = kNone;
        free_kept(gadgets_[data].keep);
        gadgets_[data] = {};
        gadget_free_.push_back(data);
    } else if (kind == block_kind::kMovingPiston) {
        moving_[data] = {};
        moving_free_.push_back(data);
        for (u32& entry : moving_order_)  // (its place in the order ends with it; the pass that walks the list packs it)
            if (entry == data) entry = kNone;
    }
}

u32 Game::keep_tag(std::span<const u8> tag) { return tag.empty() ? kNone : keep_bytes(tag); }

// A handle with kOpaqueBlockEntity is followed to its entry wherever it is met - written, shown,
// freed - so it names one whatever the tag is: of no bytes for a block entity nobody has a tag of.
// (kNone with the bit is kNone, and without it again an index far beyond every entry: a world of
// terrain went down when it saved the potent sulfur of its first spring.)
u32 Game::keep_opaque(std::span<const u8> tag) { return keep_bytes(tag) | kOpaqueBlockEntity; }

u32 Game::keep_bytes(std::span<const u8> tag) {
    u32 index;
    if (!opaque_free_.empty()) {
        index = opaque_free_.back();
        opaque_free_.pop_back();
    } else {
        index = static_cast<u32>(opaque_.size());
        opaque_.emplace_back();
    }
    opaque_[index].assign(tag.begin(), tag.end());
    return index;
}

void Game::drop_kept(u32& keep) {
    if (keep == kNone) return;
    opaque_[keep] = {};
    opaque_free_.push_back(keep);
    keep = kNone;
}

void Game::write_block_entities(const world::Chunk& c, base::ByteBuf& out) const {
    if (c.block_entity_count == 0) return;
    put_block_entities_head(out, c.block_entity_count);
    const auto kept = [&](u32 index) {
        put_counted(out, index == kNone ? std::span<const u8>{} : std::span<const u8>{opaque_[index]});
    };
    for (u32 i = 0; i < c.block_entity_count; ++i) {
        const world::BlockEntityRef& be = c.block_entities[i];
        const BlockPos pos{c.x * 16 + (be.xz >> 4), be.y, c.z * 16 + (be.xz & 15)};
        const u32 kind = world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind;
        const bool opaque = (be.data & kOpaqueBlockEntity) != 0;
        put_block_entity(out, be.xz, be.y, be.type,
                         opaque                                                        ? kKept
                         : kind == block_kind::kHopper || kind == block_kind::kCrafter ? kMachine
                         : numbered(kind)                                              ? kNumbered
                         : chest_kind(kind)                                            ? kChest
                         : sign_kind(kind)                                             ? kSign
                         : kind == block_kind::kConduit                                ? kConduit
                         : kind == block_kind::kSculkCatalyst                          ? kCatalyst
                         : gadget_kind(kind)                                           ? kGadget
                         : kind == block_kind::kMovingPiston                           ? kMoving
                                                                                       : kFurnace);
        if (opaque) {
            kept(be.data & ~kOpaqueBlockEntity);
        } else if (kind == block_kind::kConduit) {  // whom it hunts (ConduitBlockEntity.saveAdditional: Target)
            const Conduit& conduit = conduits_[be.data];
            u8* p = out.reserve(17);
            p = put_u8(p, conduit.hunting ? 1 : 0);
            if (conduit.hunting) p = proto::put_uuid(p, conduit.target);
            out.commit(p);
            kept(conduit.keep);
        } else if (kind == block_kind::kSculkCatalyst) {  // (SculkCatalystBlockEntity.saveAdditional: the spreader's cursors)
            kept(gadgets_[be.data].keep);
            write_sculk_cursors(gadgets_[be.data], out);
        } else if (kind == block_kind::kBeehive || kind == block_kind::kCommandBlock || kind == block_kind::kSpawner ||
                   kind == block_kind::kEndGateway || kind == block_kind::kTrialSpawner || kind == block_kind::kCreakingHeart ||
                   ear_kind(kind)) {
            // (as they are now: a hive's bees count their ticks in it, a command block runs every tick, a spawner waits,
            // a gateway grows older, a trial goes on, a vibration is on its way)
            out.commit(put_be32(out.reserve(4), 0));
            if (kind == block_kind::kBeehive)
                hive_record(be.data, record_scratch_);
            else if (kind == block_kind::kSpawner)
                spawner_record(be.data, record_scratch_);
            else if (kind == block_kind::kTrialSpawner)
                trial_spawner_record(be.data, record_scratch_);
            else if (kind == block_kind::kEndGateway)
                gateway_record(be.data, record_scratch_);
            else if (kind == block_kind::kCreakingHeart)
                heart_record(be.data, record_scratch_);
            else if (ear_kind(kind))
                ear_record(be.data, kind == block_kind::kSculkShrieker, record_scratch_);
            else
                command_block_record(be.data, record_scratch_);
            put_counted(out, {record_scratch_.data, record_scratch_.len});
        } else if (gadget_kind(kind)) {
            // (A bell's number is this run's alone: vanilla keeps nothing of a ring either.)
            const i32 value = kind == block_kind::kBell ? 0 : gadgets_[be.data].value;
            out.commit(put_be32(out.reserve(4), static_cast<u32>(value)));
            kept(gadgets_[be.data].keep);
        } else if (kind == block_kind::kMovingPiston) {  // (PistonMovingBlockEntity.saveAdditional: progressO)
            const MovingPiston& m = moving_[be.data];
            u8* p = out.reserve(kVarIntMaxBytes + 6);
            p = put_varint(p, m.moved);
            p = put_u8(p, m.direction);
            p = put_u8(p, static_cast<u8>((m.extending ? 1 : 0) | (m.source ? 2 : 0)));
            out.commit(put_f32(p, m.progress_o));
        } else if (sign_kind(kind)) {
            const Sign& sign = signs_[be.data];
            *out.reserve(1) = static_cast<u8>((sign.waxed ? kSignWaxed : 0) | (sign.allow_op ? kSignAllowsOp : 0));
            ++out.len;
            put_counted(out, sign.text[0]);
            put_counted(out, sign.text[1]);
            kept(sign.keep);
        } else if (chest_kind(kind)) {
            const Chest& chest = chests_[be.data];
            for (const ItemStack& stack : chest.items) item::write_kept(out, stack);
            if (chest.hopper || chest.crafter) {  // kMachine
                u8* p = out.reserve(11);
                p = put_be32(p, static_cast<u32>(chest.timer));
                p = put_be16(p, chest.disabled);
                p = put_be32(p, static_cast<u32>(chest.crafting));
                out.commit(put_u8(p, chest.triggered ? 1 : 0));
            }
            if (numbered(kind)) {  // kNumbered
                u8* p = out.reserve(4 * Chest::kNumbers);
                for (const i32 v : chest.num) p = put_be32(p, static_cast<u32>(v));
                out.commit(p);
            }
            kept(chest.keep);
        } else {
            const Furnace& f = furnaces_[be.data];
            for (const ItemStack& stack : f.items) item::write_kept(out, stack);
            u8* p = out.reserve(20);
            for (u32 d = 0; d < Furnace::kDataCount; ++d) p = put_be32(p, static_cast<u32>(f.data(d)));
            out.commit(put_f32(p, f.speed));
            kept(f.keep);
        }
    }
}

// What generation made of block entities in a chunk that is new (world::ChunkParts::made_block_entities):
// each becomes the game's as one of an imported world does - a chest, a furnace or a sign that the
// game can read is its own, anything else is kept as its tag (a spawner, a nest of bees, a chest that
// names its loot) - and one generation only knew to be there is as its block makes it: a new chest,
// furnace or sign, or - of a block that is not the game's: potent sulfur, a sculk sensor - one that is
// kept with no tag at all. The chunk has them from now on, and is written with them.
void Game::read_made_block_entities(world::Chunk& c, std::span<const u8> bytes) {
    if (bytes.empty()) return;
    usize at = 0;
    bool any = false;
    while (at + 8 <= bytes.size()) {
        const u32 place = load_le<u32>(bytes.data() + at), len = load_le<u32>(bytes.data() + at + 4);
        at += 8;
        if (len > bytes.size() - at) break;
        const std::span<const u8> tag = bytes.subspan(at, len);
        at += len;
        const BlockPos pos{c.x * 16 + static_cast<i32>(place & 15), world_.min_y() + static_cast<i32>(place >> 8),
                           c.z * 16 + static_cast<i32>(place >> 4 & 15)};
        const world::BlockState state = world_.block(pos.x, pos.y, pos.z);
        const world::BlockInfo& info = world::block_info_of(state);
        const u32 type = info.block_entity;
        if (!(world::flags_of(state) & world::state::kBlockEntity) || type >= gen::block_entity_type::kCount) continue;
        if (UNLIKELY(world_.block_entity(pos.x, pos.y, pos.z) != nullptr)) {
            if (tag.empty()) continue;
            take_block_entity_away(pos);  // (as read_block_entities)
        }
        any = true;
        if (!tag.empty() && adopt_kept_block_entity(pos, state, type, tag)) continue;
        if (tag.empty() && chest_kind(info.kind)) {
            world_.add_block_entity(pos.x, pos.y, pos.z, type, new_chest(pos));
            if (info.kind == block_kind::kCampfire) show_items(pos);
            if (info.kind == block_kind::kShelf) show_shelf(pos);
            if (info.kind == block_kind::kDecoratedPot) show_pot(pos);
        } else if (tag.empty() && info.kind == block_kind::kFurnace) {
            world_.add_block_entity(pos.x, pos.y, pos.z, type, new_furnace(pos, cooker_of(type)));
        } else if (tag.empty() && sign_kind(info.kind)) {
            world_.add_block_entity(pos.x, pos.y, pos.z, type, new_sign(pos));
        } else if (tag.empty() && info.kind == block_kind::kConduit) {
            world_.add_block_entity(pos.x, pos.y, pos.z, type, new_conduit(pos));
        } else if (tag.empty() && gadget_kind(info.kind)) {
            world_.add_block_entity(pos.x, pos.y, pos.z, type, new_gadget(pos));
            if (shown_gadget(info.kind)) show_decor(pos);
        } else {
            world_.add_block_entity(pos.x, pos.y, pos.z, type, keep_opaque(tag));
        }
    }
    if (any) c.dirty = true;
}

void Game::read_block_entities(world::Chunk& c, std::span<const u8> bytes) {
    if (bytes.empty()) return;
    Reader r(bytes.data(), bytes.size());
    Of of;
    const bool known = read_of(r, kVersion, of);
    const u32 count = r.varint();
    if (!r.ok || !known) {
        LOG_ERROR("chunk %d, %d: its block entities are of a version this server does not read", c.x, c.z);
        world_.store().put_aside(c.x, c.z, "block-entities", bytes);
        return;
    }
    Unread unread;
    const auto keep = [&](std::span<const u8> tag) { return keep_tag(tag); };
    const auto stacks = [&](ItemStack* to, u32 n) {
        for (u32 i = 0; i < n; ++i) {
            // A stack this server would not take from a client it does not take from a file: the slot is empty.
            unread.stack(r, to[i], of.old, "a block entity");
        }
    };
    base::ByteBuf held;  // (the tag of the one that is read)
    for (u32 i = 0; i < count && r.ok; ++i) {
        const u8 xz = r.u8v();
        const i32 y = static_cast<i16>(r.be16());
        const u32 type = older::now(of.old, Kind::kBlockEntityType, r.varint());
        const u8 record = r.u8v();
        if (!r.ok) break;
        const auto its_tag = [&] {
            const std::span<const u8> tag = r.bytes(r.varint());
            if (LIKELY(!of.old) || !r.ok || type >= gen::block_entity_type::kCount) return tag;
            return now_of(of, nbt::upgrade::What::kBlockEntity, gen::block_entity_type::kNames[type], tag, held);
        };
        const BlockPos pos{c.x * 16 + (xz >> 4), y, c.z * 16 + (xz & 15)};
        const world::BlockState state = world_.block(pos.x, pos.y, pos.z);
        const u32 kind = world::block_info_of(state).kind;
        // A block entity stands where a block has one, once (LevelChunk.setBlockEntity checks the same).
        bool fits = (world::flags_of(state) & world::state::kBlockEntity) && y >= world_.min_y() && y <= world_.max_y() &&
                    type < gen::block_entity_type::kCount;
        // ...and what the file has of it is what it is. Nobody is to have made one in a chunk that was not read yet
        // (make_missing, set_block): but what a chest holds is worth a second lock.
        if (UNLIKELY(fits && world_.block_entity(pos.x, pos.y, pos.z) != nullptr)) {
            fits = world::block_info_of(state).block_entity == type;
            if (fits) take_block_entity_away(pos);
        }
        if (record == kKept) {
            const std::span<const u8> tag = its_tag();
            // One that was kept with no tag at all, of a block that is the game's now - a creaking heart a tree was grown with
            // while nobody here knew what that was: it is made as a new one is (read_made_block_entities).
            if (r.ok && fits && tag.empty() && gadget_kind(kind)) {
                world_.add_block_entity(pos.x, pos.y, pos.z, type, new_gadget(pos));
                if (shown_gadget(kind)) show_decor(pos);
                c.dirty = true;
                continue;
            }
            // What an import could not make ours on a worker (a chest with a name, a stack with
            // components) is made ours here, where the item codecs may be used - if it can be.
            // (A sculk sensor or a shrieker without a tag is one of before they were this server's, as generation or a
            // catalyst made it: it hears from now on.)
            if (r.ok && fits && tag.empty() && ear_kind(kind))
                world_.add_block_entity(pos.x, pos.y, pos.z, type, new_gadget(pos));
            else if (r.ok && fits && !adopt_kept_block_entity(pos, state, type, tag))
                world_.add_block_entity(pos.x, pos.y, pos.z, type, keep_opaque(tag));
        } else if (record == kChest || record == kMachine || record == kNumbered) {
            Chest chest;
            stacks(chest.items, Chest::kSlots);
            if (record == kMachine) {
                chest.timer = static_cast<i32>(r.be32());
                chest.disabled = r.be16();
                chest.crafting = of.version >= 8 ? static_cast<i32>(r.be32()) : r.u8v();
                chest.triggered = r.u8v() != 0;
            }
            if (record == kNumbered)
                for (i32& v : chest.num) v = static_cast<i32>(r.be32());
            const std::span<const u8> tag = its_tag();
            if (!r.ok || !fits || !chest_kind(kind)) continue;
            const u32 data = new_chest(pos);
            for (u32 s = 0; s < Chest::kSlots; ++s) chests_[data].items[s] = std::move(chest.items[s]);
            if (record == kMachine) {
                if (chests_[data].hopper) chests_[data].timer = chest.timer;
                if (chests_[data].crafter)
                    chests_[data].disabled = chest.disabled & 0x1FF, chests_[data].crafting = chest.crafting,
                    chests_[data].triggered = chest.triggered;
            }
            if (record == kNumbered && numbered(kind)) {
                for (u32 n = 0; n < Chest::kNumbers; ++n) chests_[data].num[n] = chest.num[n];
                // (What a brewing stand brews is the one of its numbers that is an item's; -1: nothing it could be, and it
                // stops.)
                if (kind == block_kind::kBrewingStand)
                    chests_[data].num[Chest::kBrewReagent] =
                        static_cast<i32>(older::now(of.old, Kind::kItem, static_cast<u32>(chest.num[Chest::kBrewReagent])));
                // What no game leaves there is not taken: a song no disc of it has, a time that is negative. (The slot of a
                // bookshelf that was touched last is any int: a tag may have said it.)
                if (kind == block_kind::kJukebox) {
                    chests_[data].num[Chest::kSong] = chests_[data].num[Chest::kSongTicks] = 0;
                    if (chest.num[Chest::kSong] != 0) jukebox_resume(data, std::max(chest.num[Chest::kSongTicks], 0));
                    // (The slot it came to last is any int a tag gave it.)
                    if (!chests_[data].num[Chest::kHasPlaylist]) chests_[data].num[Chest::kPlaylist] = -1;
                }
                // (A lectern's book says how many pages it has; the page is one of them.)
                if (kind == block_kind::kLectern) lectern_set_book(data, chests_[data].items[0].take(), chest.num[Chest::kPage]);
            }
            chests_[data].keep = keep(tag);
            world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
            if (kind == block_kind::kCampfire) show_items(pos);
            if (kind == block_kind::kShelf) show_shelf(pos);  // what it holds, for the chunk's packet
            if (kind == block_kind::kDecoratedPot) show_pot(pos);
        } else if (record == kFurnace || record == kFurnaceV1) {
            Furnace f;
            stacks(f.items, Furnace::kSlots);
            f.lit_remaining = static_cast<i32>(r.be32());
            f.lit_total = static_cast<i32>(r.be32());
            f.cook = static_cast<i32>(r.be32());
            f.cook_total = static_cast<i32>(r.be32());
            if (record == kFurnace) f.speed = r.f32();
            const std::span<const u8> tag = its_tag();
            if (!r.ok || !fits || kind != block_kind::kFurnace) continue;
            const u32 data = new_furnace(pos, cooker_of(world::block_info_of(state).block_entity));
            Furnace& to = furnaces_[data];
            for (u32 s = 0; s < Furnace::kSlots; ++s) to.items[s] = std::move(f.items[s]);
            to.lit_remaining = f.lit_remaining, to.lit_total = f.lit_total, to.cook = f.cook, to.cook_total = f.cook_total;
            to.speed = f.speed;
            to.keep = keep(tag);
            world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        } else if (record == kSign) {
            const u8 flags = r.u8v();
            const std::span<const u8> front = r.bytes(r.varint()), back = r.bytes(r.varint());
            const std::span<const u8> tag = its_tag();
            if (!r.ok || !fits || !sign_kind(kind)) continue;
            // A text is read by the reader a client's is read by, or the side is empty.
            base::ByteBuf checked[2];
            const std::span<const u8> sides[2] = {front, back};
            const u32 data = new_sign(pos);
            for (u32 side = 0; side < 2; ++side) {
                if (sides[side].empty() || item::check_value(item::component::kSignTextFront, sides[side], checked[side],
                                                             item::Known::kNothing, of.old) != item::Verdict::kOk)
                    continue;
                if (flags & kSignAllowsOp) drop_filtered_lines(checked[side]);  // (as of any that is loaded: read_sign_tag)
                signs_[data].text[side].assign(checked[side].data, checked[side].data + checked[side].len);
            }
            signs_[data].waxed = (flags & kSignWaxed) != 0;
            signs_[data].allow_op = (flags & kSignAllowsOp) != 0;
            signs_[data].keep = keep(tag);
            world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
            show_sign(data);  // its text, for the chunk's packet
        } else if (record == kConduit) {
            const bool hunting = r.u8v() != 0;
            const Uuid target = hunting ? r.uuid() : Uuid{};
            const std::span<const u8> tag = its_tag();
            if (!r.ok || !fits || kind != block_kind::kConduit) continue;
            const u32 data = new_conduit(pos);
            conduits_[data].hunting = hunting, conduits_[data].target = target;
            conduits_[data].keep = keep(tag);
            world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
            if (hunting) show_conduit(data);  // whom it hunts, for the chunk's packet
        } else if (record == kMoving) {
            const u32 moved = older::state(of.old, r.varint());
            const u8 direction = r.u8v(), flags = r.u8v();
            const float progress = r.f32();
            if (!r.ok || !fits || kind != block_kind::kMovingPiston || moved >= gen::block::kStateCount || direction > 5)
                continue;
            const u32 data =
                new_moving_piston(pos, static_cast<world::BlockState>(moved), direction, flags & 1, (flags & 2) != 0);
            moving_[data].progress = moving_[data].progress_o = progress;
            world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
            show_moving_piston(data);
        } else if (record == kGadget) {
            const i32 value = static_cast<i32>(r.be32());
            const std::span<const u8> tag = its_tag();
            if (!r.ok || !fits || !gadget_kind(kind)) continue;
            const u32 data = new_gadget(pos);
            if (kind == block_kind::kBeehive || kind == block_kind::kCommandBlock || kind == block_kind::kSpawner ||
                kind == block_kind::kEndGateway || kind == block_kind::kTrialSpawner || kind == block_kind::kCreakingHeart ||
                ear_kind(kind)) {
                // its state into its entry (nothing scheduled: it is no part of the world yet), its components kept
                nbt::Doc doc;
                if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) {
                    std::string why;
                    if (Hive* h = kind == block_kind::kBeehive ? hive_of(data) : nullptr) read_hive_tag(doc.root(), *h);
                    if (CommandBlockState* b = kind == block_kind::kCommandBlock ? command_block_of(data) : nullptr)
                        if (read_command_block_tag(doc.root(), *b, why)) b->automatic = bool_or(doc.root(), "auto", false);
                    if (SpawnerState* s = kind == block_kind::kSpawner ? spawner_of(data) : nullptr)
                        read_spawner_tag(doc.root(), *s, pos, false);
                    if (TrialSpawner* s = kind == block_kind::kTrialSpawner ? trial_spawner_of(data) : nullptr)
                        read_trial_spawner(doc.root(), *s);
                    if (Gateway* g = kind == block_kind::kEndGateway ? gateway_of(data) : nullptr)
                        read_gateway_tag(doc.root(), *g);
                    if (CreakingHeart* h = kind == block_kind::kCreakingHeart ? heart_of(data) : nullptr)
                        read_heart_tag(doc.root(), *h);
                    if (Ear* ear = ear_kind(kind) ? ear_of(data) : nullptr)
                        read_ear_tag(doc.root(), kind == block_kind::kSculkShrieker, *ear);
                    if (const nbt::Tag components = doc.root().get("components"); components.type == nbt::kCompound) {
                        base::ByteBuf kept_components;
                        nbt::Writer w(kept_components);
                        w.root(nbt::kCompound);
                        w.put_raw("components", nbt::kCompound, components.bytes());
                        w.end_compound();
                        gadgets_[data].keep = keep({kept_components.data, kept_components.len});
                    }
                }
                world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
                if (kind == block_kind::kSpawner) show_spawner(pos);  // what a client is shown of it, for the chunk's packet
                if (kind == block_kind::kEndGateway) show_gateway(pos);
                if (kind == block_kind::kTrialSpawner) show_trial_spawner(pos);
                if (kind == block_kind::kCreakingHeart) show_heart(pos);
                continue;
            }
            gadgets_[data].value = kind == block_kind::kBell ? 0 : value;
            gadgets_[data].keep = keep(tag);
            world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
            if (shown_gadget(kind)) show_decor(pos);  // what a client is shown of it, for the chunk's packet
        } else if (record == kCatalyst) {
            const std::span<const u8> tag = its_tag();
            const u32 cursors = r.u8v();
            const bool adopt = r.ok && fits && kind == block_kind::kSculkCatalyst && cursors <= SculkSpread::kMaxCursors;
            u32 data = kNone;
            if (adopt) {
                data = new_gadget(pos);
                gadgets_[data].keep = keep(tag);
                world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
                if (cursors != 0) {
                    spreads_.push_back({data, {}});
                    gadgets_[data].value = static_cast<i32>(spreads_.size());
                }
            }
            for (u32 n = 0; n < cursors && r.ok; ++n) {
                SculkCursor cursor;
                cursor.x = static_cast<i32>(r.be32()), cursor.y = static_cast<i32>(r.be32()),
                cursor.z = static_cast<i32>(r.be32());
                cursor.charge = std::min<i32>(r.be16(), 1000);
                cursor.decay_delay = std::min<u8>(r.u8v(), 1);
                cursor.update_delay = std::max(0, static_cast<i32>(r.be32()));
                const u8 faces = r.u8v();
                cursor.facings = faces < 64 ? static_cast<i8>(faces) : i8{-1};
                if (r.ok && adopt) spreads_.back().cursors.push_back(cursor);
            }
        } else {
            r.ok = false;
        }
    }
    if (UNLIKELY(!r.ok)) unread.add("they end too early");
    if (UNLIKELY(unread.count)) {
        LOG_ERROR("chunk %d, %d: not all of its block entities can be read (%u: %s)", c.x, c.z, unread.count,
                  unread.first.c_str());
        world_.store().put_aside(c.x, c.z, "block-entities", bytes);
    }
}

// One goes without a word: nothing of it is spilled, and whoever has it open has it no more.
void Game::take_block_entity_away(BlockPos pos) {
    const u32 kind = world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind;
    u32 data = 0;
    if (!world_.remove_block_entity(pos.x, pos.y, pos.z, data)) return;
    if (!(data & kOpaqueBlockEntity) && (chest_kind(kind) || kind == block_kind::kFurnace)) close_menus_on(kind, data);
    free_block_entity(kind, data);
}

// The chunk leaves the world: what its block entities hold has been written; their entries go.
void Game::drop_block_entities(world::Chunk& c) {
    for (u32 i = 0; i < c.block_entity_count; ++i) {
        const world::BlockEntityRef& be = c.block_entities[i];
        const u32 kind = world::block_info_of(world_.block(c.x * 16 + (be.xz >> 4), be.y, c.z * 16 + (be.xz & 15))).kind;
        if (!(be.data & kOpaqueBlockEntity) && (chest_kind(kind) || kind == block_kind::kFurnace)) {
            // Nobody can have it open - a menu closes four blocks away, a chunk leaves far beyond
            // every view - but an entry must not go while a menu names it.
            close_menus_on(kind, be.data);
        }
        free_block_entity(kind, be.data);
    }
    c.block_entity_count = 0;
    std::free(c.block_entity_index);  // (the table that found them: world::Dimension::block_entity makes it anew)
    c.block_entity_index = nullptr;
    c.block_entity_index_mask = 0;
}

// ---------------------------------------------------------------------------- entities

// The entities that stand in one chunk (entities_at_, sorted, has them): written, and - when the
// chunk leaves - taken out of the world by the caller.
void Game::write_entities(u64 chunk, base::ByteBuf& out) {
    const auto first = std::lower_bound(entities_at_.begin(), entities_at_.end(), chunk,
                                        [](const EntityAt& e, u64 key) { return e.chunk < key; });
    if (first == entities_at_.end() || first->chunk != chunk) return;
    out.commit(put_of(out.reserve(kOfBytes), kEntitiesVersion));
    for (auto it = first; it != entities_at_.end() && it->chunk == chunk; ++it)
        if (LIKELY(!never_saved(ents_.type[ents_.by_slot(it->slot)]))) write_group(it->slot, out);
}

void Game::group_of(u32 slot, std::vector<u32>& out) const {
    out.assign(1, slot);
    ents_.riding.indirect(slot, out);
    std::erase_if(out, [&](u32 who) { return ents_.by_slot(who) < players_.size(); });
}

// Entity.saveWithoutId's "Passengers" - one list and not a list in a list: a stack of a thousand is a thousand records long, and
// nothing goes a thousand deep to write or to read it. A player is in its own file (saveAsPassenger: getEncodeId is null), and
// nobody sits on one.
void Game::write_group(u32 slot, base::ByteBuf& out) {
    if (LIKELY(ents_.riding.passengers(slot).empty())) {
        write_entity(slot, out);
        return out.commit(put_u8(out.reserve(1), 0));
    }
    std::vector<u32> all;
    group_of(slot, all);
    write_group(all, seats_in(all), out);
}

// ...with who sits on whom as it was asked before (seats_in): by now they may all have got off (Game::cross_entity).
void Game::write_group(const std::vector<u32>& all, const std::vector<u32>& on, base::ByteBuf& out) {
    write_entity(all[0], out);
    out.commit(put_varint(out.reserve(kVarIntMaxBytes), static_cast<u32>(all.size() - 1)));
    for (usize i = 1; i < all.size(); ++i) {
        out.commit(put_varint(out.reserve(kVarIntMaxBytes), on[i]));
        write_entity(all[i], out);
    }
}

std::vector<u32> Game::seats_in(const std::vector<u32>& all) const {
    std::vector<u32> on(all.size(), 0);
    for (usize i = 1; i < all.size(); ++i) {
        on[i] = static_cast<u32>(i - 1);  // (as a rule the one before it, or near that)
        for (const u32 vehicle = ents_.riding.vehicle(all[i]); all[on[i]] != vehicle;) --on[i];
    }
    return on;
}

namespace {

// What an entity's record begins with (Game::write_entity): where it was, how it moved and how it was turned. (`r` is a copy: the
// record is still to be read.)
struct Head {
    double at[3] = {0, 0, 0}, v[3] = {0, 0, 0};
    float yaw = 0, pitch = 0;
};
Head head_of(Reader r) {
    Head h;
    r.u8v(), r.varint(), r.uuid();
    for (double& d : h.at) d = r.f64();
    for (double& d : h.v) d = r.f64();
    h.yaw = r.f32(), h.pitch = r.f32();
    return h;
}
Seat seat_from(const Head& vehicle, const Head& who) {
    Seat s;
    for (u32 a = 0; a < 3; ++a) s.at[a] = who.at[a] - vehicle.at[a], s.v[a] = who.v[a];
    s.turned[0] = who.yaw - vehicle.yaw, s.turned[1] = who.pitch - vehicle.pitch;
    s.yaw = who.yaw, s.pitch = who.pitch;
    return s;
}

}  // namespace

// ...made again (EntityType.loadEntityRecursive): the vehicle, then who sits on it, each as it is read ("passenger.startRiding(
// entity, true, false)"). What cannot be made in this world - a monster, in peace - is not, and nor is who sat on it. Of one that
// is here already whoever sat on it and is not stands by itself: nobody is lost for it.
bool Game::read_group(Reader& r, const Of& of, const Placed* at, u32& slot, i64 ahead) {
    const Head first = at ? head_of(r) : Head{};
    if (!read_entity(r, of, at, slot, ahead)) return false;
    if (of.version < 8) return true;
    const u32 riders = r.varint();
    if (LIKELY(riders == 0)) return r.ok;
    struct There {
        entity::Handle who;
        bool made, twin;
    };
    std::vector<There> there;
    const auto note = [&](u32 who) {
        there.push_back({who == kNone ? entity::Handle{0} : ents_.handle(ents_.by_slot(who)), who != kNone, twin_read_});
    };
    note(slot);
    for (u32 i = 0; i < riders; ++i) {  // (as many as there are bytes for, whatever it says)
        const u32 on = r.varint();
        if (!r.ok || on > i) return r.ok = false;
        // From another dimension it is made where its own transition has it, as far from what it sits on as it was put from that
        // in getting off (Entity.calculatePassengerTransition), and sits there with that one's next tick: this is where it is
        // first shown to who sees it come.
        Placed place;
        if (at) place = behind(seat_from(first, head_of(r)), *at);
        u32 who;
        if (!read_entity(r, of, at ? &place : nullptr, who, ahead)) return false;
        const There vehicle = there[on];
        if (who != kNone && !vehicle.made && !vehicle.twin) {
            remove_entity(who, true);
            who = kNone;
        }
        note(who);
        if (who == kNone || !vehicle.made) continue;
        if (const u32 its = ents_.resolve(vehicle.who); its != kNone) start_riding(ents_.by_slot(who), its, true, false);
    }
    return true;
}

// Out of the world with everybody on it, and nothing falls: it is in a chunk's bytes, a player's file or another dimension's
// mail. (A player who sits there stays.)
void Game::take_group(u32 slot) {
    if (LIKELY(ents_.riding.passengers(slot).empty())) return remove_entity(slot, true);
    std::vector<u32> all;
    group_of(slot, all);
    for (usize i = all.size(); i-- > 0;) remove_entity(all[i], true);
}

// "hasExactlyOnePlayerPassenger()", of what rides nothing itself: the player, where one and no more sits on it or on who does -
// whose it is then: it comes and goes with that one, and is in that one's file (ServerPlayer.saveParentVehicle, shouldBeSaved).
u32 Game::only_player_on(u32 slot) {
    u32 one = kNone;
    if (LIKELY(ents_.riding.passengers(slot).empty())) return one;
    aboard_.clear();
    ents_.riding.indirect(slot, aboard_);
    for (const u32 who : aboard_) {
        const u32 row = ents_.by_slot(who);
        if (row >= players_.size()) continue;
        if (one != kNone) return kNone;
        one = row;
    }
    return one;
}

// One entity's record, as the top of this file lays it out (of the version kEntitiesVersion). What a chunk keeps
// of an entity, and what crosses to another dimension of it (server/portals.cpp): the same bytes.
void Game::write_entity(u32 slot, base::ByteBuf& out) {
    {
        const u32 row = ents_.by_slot(slot);
        const u32 type = ents_.type[row];
        const bool is_item = slot < item_of_slot_.size() && item_of_slot_[slot] != kNone;
        const bool is_falling = slot < falling_.size() && falling_[slot].alive;
        const bool is_orb = slot < orbs_.size() && orbs_[slot].alive;
        const bool shot = is_shot(slot);
        const phys::Body* body = slot < movers_.size() && movers_[slot].kind != gp::kMoverNone ? &movers_[slot].body : nullptr;
        u8* p = out.reserve(1 + kVarIntMaxBytes + 16 + 48 + 12 + 1 + 8);
        p = put_u8(p, is_item                     ? kItem
                      : is_falling                ? kFalling
                      : is_orb                    ? kOrb
                      : shot                      ? kShot
                      : type == entity_type::kTnt ? kTnt
                                                  : kOther);
        p = put_varint(p, type);
        p = proto::put_uuid(p, ents_.uuid[row]);
        const u32 on = vehicle_of(row);  // ("Pos": "new Vec3(vehicle.getX(), getY(), vehicle.getZ())" of who rides)
        p = put_f64(put_f64(put_f64(p, ents_.x[on == kNone ? row : on]), ents_.y[row]), ents_.z[on == kNone ? row : on]);
        p = put_f64(put_f64(put_f64(p, ents_.vx[row]), ents_.vy[row]), ents_.vz[row]);
        p = put_f32(put_f32(put_f32(p, ents_.yaw[row]), ents_.pitch[row]), ents_.head_yaw[row]);
        p = put_u8(p, static_cast<u8>(((ents_.flags[row] & entity::flag::kOnGround) ? kOnGround : 0) |
                                      ((ents_.flags[row] & entity::flag::kNoGravity) ? kNoGravity : 0)));
        out.commit(put_f64(p, body ? body->fall_distance : 0.0));
        if (is_item) {
            const u32 k = item_of_slot_[slot];
            item::write_kept(out, ents_.item[row]);
            // ItemEntity.addAdditionalSaveData: three shorts.
            p = out.reserve(6);
            p = put_be16(p, static_cast<u16>(item_age(k)));
            p = put_be16(p, static_cast<u16>(item_pickup_delay(k)));
            out.commit(put_be16(p, static_cast<u16>(item_health_[k])));
        } else if (is_falling) {
            const Falling& f = falling_[slot];
            p = out.reserve(kVarIntMaxBytes + 5);
            p = put_varint(p, ents_.block_state[row]);
            p = put_be32(p, static_cast<u32>(f.time));
            out.commit(put_u8(p, static_cast<u8>((f.drop_item ? kDropItem : 0) | (f.cancel_drop ? kCancelDrop : 0))));
        } else if (is_orb) {
            const Orb& orb = orbs_[slot];
            p = out.reserve(10);
            p = put_be16(p, static_cast<u16>(static_cast<i16>(ents_.fuse[row])));
            p = put_be32(p, static_cast<u32>(orb.count));
            p = put_be16(p, static_cast<u16>(orb.age));
            out.commit(put_be16(p, static_cast<u16>(orb.health)));
        } else if (shot) {
            const Shot& s = shots_[slot];
            const bool arrow = arrow_kind(s.kind);
            p = out.reserve(17);
            p = put_u8(p, static_cast<u8>((s.has_owner ? kShotOwner : 0) | (s.left_owner ? kShotLeftOwner : 0) |
                                          (s.has_been_shot ? kShotHasBeenShot : 0) | (s.arrow.in_ground ? kShotInGround : 0) |
                                          ((ents_.shot_flags[row] & entity::shot::kCritical) ? kShotCritical : 0) |
                                          (s.arrow.has_last_state ? kShotLastState : 0)));
            if (s.has_owner) p = proto::put_uuid(p, s.owner_uuid);
            out.commit(p);
            item::write_kept(out, ents_.item[row]);
            if (arrow) {
                p = out.reserve(12 + kVarIntMaxBytes);
                p = put_be16(p, static_cast<u16>(static_cast<i16>(s.arrow.life)));
                p = put_u8(put_u8(p, s.arrow.shake), s.pickup);
                p = put_f64(p, s.base_damage);
                out.commit(put_varint(p, s.arrow.last_state));
                item::write_kept(out, s.weapon);
            } else if (s.kind == kShotBullet) {
                // A ShulkerBullet: whom it is after, the way it goes, its steps, what it steers for.
                p = out.reserve(1 + 16 + 1 + 4 + 24);
                p = put_u8(p, static_cast<u8>((s.target.some ? 1 : 0) | (s.dir != kNoBulletDir ? 2 : 0)));
                if (s.target.some) p = proto::put_uuid(p, s.target.id);
                p = put_u8(p, s.dir);
                p = put_be32(p, static_cast<u32>(s.steps));
                out.commit(put_f64(put_f64(put_f64(p, s.steer[0]), s.steer[1]), s.steer[2]));
            }
        } else if (type == entity_type::kTnt) {
            out.commit(put_be16(out.reserve(2), static_cast<u16>(ents_.fuse[row])));
        }
        // What a tag said of it, as a tag (write_cold_tag): VarInt n + n bytes, n = 0 for nothing. Whoever lives is asked
        // for all of it, and has nothing to say when nothing was written: what a class keeps behind its mind is known to
        // its own writer, and to no list here that a new one could be left out of. (Of the rest only what is cold, what
        // burns, what a boat or a cart carries, what a falling block hurts, and what a projectile's record has no place for -
        // shot_tells -: an item, an orb and an arrow have their records.)
        base::ByteBuf& told = record_scratch_;
        told.clear();
        const bool living = entity_type::kInfo[type].living;
        if (living || ents_.cold(row) || is_cloud(slot) || is_item_spawner(slot) || fire_of(row) != 0 || hangs(row) ||
            type == entity_type::kEndCrystal || type == entity_type::kEvokerFangs || entity::is_hull(type) ||
            (shot && shot_tells(slot)) || tnt_lit_.find(slot) != nullptr || (is_falling && falling_[slot].hurts) ||
            (is_item && !(item_thrower_[item_of_slot_[slot]] == Uuid{}))) {
            nbt::Writer w(told);
            w.root(nbt::kCompound);
            const usize nothing = told.len;
            if (living) last_hurt_by_mob(row);  // (one that has died since is forgotten: write_hurt_by)
            write_cold_tag(row, w);
            if (told.len != nothing)
                w.end_compound();
            else
                told.clear();
        }
        put_counted(out, {told.data, told.len});
        // Its attributes, of a record that can be of something alive: VarInt n + n bytes, n = 0
        // for what has none or was never asked for one.
        if (is_item || is_falling || is_orb || shot || type == entity_type::kTnt) return;
        told.clear();
        if (living && (ents_.attrs.touched(slot) || ents_.attrs.implicit_bonus(slot))) ents_.attrs.save(slot, told);
        put_counted(out, {told.data, told.len});
    }
}

void Game::read_entities(world::Chunk& c, std::span<const u8> bytes) {
    c.saved_entities = !bytes.empty();
    if (bytes.empty()) return;
    Reader r(bytes.data(), bytes.size());
    Of of;
    if (!read_of(r, kEntitiesVersion, of)) {
        LOG_ERROR("chunk %d, %d: its entities are of a version this server does not read", c.x, c.z);
        world_.store().put_aside(c.x, c.z, "entities", bytes);
        return;
    }
    Unread unread;
    unread_ = &unread;
    u32 slot;
    read_from_ = ents_.size();  // (what is made stands behind what there is)
    while (r.ok && r.remaining() && read_group(r, of, nullptr, slot)) {}
    unread_ = nullptr;
    if (UNLIKELY(!r.ok || r.remaining()))
        unread.add(r.ok ? "there is no room for more, or nobody knows how to go on" : "they end too early");
    if (UNLIKELY(unread.count)) {
        LOG_ERROR("chunk %d, %d: not all of its entities can be read (%u: %s)", c.x, c.z, unread.count, unread.first.c_str());
        world_.store().put_aside(c.x, c.z, "entities", bytes);
    }
    // An arrow that was read before who shot it: whoever comes to see it is told whose it is, though it lies there and asks
    // no more (Projectile.getAddEntityPacket).
    for (u32 row = read_from_; row < ents_.size(); ++row)
        if (const u32 read = ents_.slot[row]; is_shot(read)) shot_owner(read);
    if (UNLIKELY(fight_ != nullptr))
        for (u32 row = read_from_; row < ents_.size(); ++row)
            if (fights_with(row)) dragon_kept(chunk_key(c.x, c.z), true);
    read_from_ = kNone;
}

// One record of those that `of` is about, made an entity of this world: `slot` is its slot, or kNone for a record
// that is passed over. False: nothing more can be read (the bytes end, or the world is full). `at`: it stands
// and moves as that says and not as its record does - an entity that comes from another dimension, whose record
// is of where it left (Entity.teleportCrossDimension: "newEntity.restoreFrom(this)", then teleportSetPosition).
// `ahead`: how far this game's clock is ahead of the one the record's game times are of (rebase).
bool Game::read_entity(Reader& r, const Of& of, const Placed* at, u32& slot, i64 ahead) {
    slot = kNone;
    twin_read_ = false;
    {
        Unread nobodys;  // (of one that comes from another dimension, or with a player)
        Unread& unread = unread_ ? *unread_ : nobodys;
        const u8 version = of.version, record = r.u8v();
        const u32 type = older::now(of.old, Kind::kEntityType, r.varint());
        const Uuid uuid = r.uuid();
        double x = r.f64(), y = r.f64(), z = r.f64(), vx = r.f64(), vy = r.f64(), vz = r.f64();
        // Entity.load (apply_entity_tag, "Rotation"): its yaw is what whole turns leave of the one it was kept with - its head
        // and its body are turned by all of that, below -, and an angle that is no number turns it nowhere.
        float yaw = r.f32(), pitch = r.f32();
        const float kept_yaw = std::isfinite(yaw) ? yaw : 0.0f;
        yaw = std::fmod(kept_yaw, 360.0f), pitch = std::isfinite(pitch) ? phys::clamp_pitch(pitch) : 0.0f;
        r.f32();  // (which way its head was turned: nothing asks, below)
        u8 flags = r.u8v();
        if (at) {
            x = at->x, y = at->y, z = at->z, vx = at->vx, vy = at->vy, vz = at->vz;
            yaw = at->yaw, pitch = at->pitch;
            if (!at->keep_ground) flags = static_cast<u8>((flags & ~kOnGround) | (at->on_ground ? kOnGround : 0));
        }
        // Shulker.setPos, which a load goes through too: the middle of a block's floor, wherever its record has it (one
        // that was kept before a shulker had a mind).
        if (UNLIKELY(type == entity_type::kShulker)) shulker_middle(x, y, z), vx = vy = vz = 0.0;
        const double fall = r.f64();
        ItemStack stack;
        u16 fuse = 0;
        i16 age = 0, delay = 0, health = 0;
        u32 falling_state = 0, falling_flags = 0;
        i32 falling_time = 0;
        i32 orb_value = 0, orb_count = 1, orb_age = 0, orb_health = 5;
        u8 shot_flags = 0, shot_shake = 0, shot_pickup = 0;
        Uuid shot_owner{};
        i32 shot_life = 0;
        double shot_damage = 2.0;
        u32 shot_state = 0;
        ItemStack weapon;
        u8 bullet_flags = 0, bullet_dir = kNoBulletDir;
        Uuid bullet_target{};
        i32 bullet_steps = 0;
        double bullet_steer[3] = {0, 0, 0};
        if (record == kShot) {
            shot_flags = r.u8v();
            if (shot_flags & kShotOwner) shot_owner = r.uuid();
            unread.stack(r, stack, of.old, "what flies");
            if (arrow_kind(shot_kind(type))) {
                shot_life = static_cast<i16>(r.be16());
                shot_shake = r.u8v(), shot_pickup = r.u8v();
                shot_damage = r.f64();
                shot_state = older::state(of.old, r.varint());
                unread.stack(r, weapon, of.old, "an arrow's weapon");
            } else if (type == entity_type::kShulkerBullet) {
                bullet_flags = r.u8v();
                if (bullet_flags & 1) bullet_target = r.uuid();
                bullet_dir = r.u8v();
                bullet_steps = static_cast<i32>(r.be32());
                for (double& d : bullet_steer) d = r.f64();
            }
        } else if (record == kItem) {
            unread.stack(r, stack, of.old, "an item that lies there");
            age = static_cast<i16>(r.be16()), delay = static_cast<i16>(r.be16());
            health = version >= 7 ? static_cast<i16>(r.be16()) : static_cast<i8>(r.u8v());
        } else if (record == kTnt) {
            fuse = r.be16();
        } else if (record == kFalling) {
            falling_state = older::state(of.old, r.varint());
            falling_time = static_cast<i32>(r.be32());
            falling_flags = r.u8v();
        } else if (record == kOrb) {
            orb_value = static_cast<i16>(r.be16());
            orb_count = static_cast<i32>(r.be32());
            orb_age = static_cast<i16>(r.be16());
            orb_health = static_cast<i16>(r.be16());
        } else if (record != kOther && record != kShot) {
            r.ok = false;
        }
        std::span<const u8> told = version >= 3 ? r.bytes(r.varint()) : std::span<const u8>{};
        std::span<const u8> attributes = version >= 4 && record == kOther ? r.bytes(r.varint()) : std::span<const u8>{};
        if (!r.ok || ents_.full()) return false;
        if (UNLIKELY(type >= entity_type::kCount)) {  // (of what flies the rest is another for each: nobody knows where it ends)
            unread.add("an entity is of no type there is");
            return record != kShot;
        }
        base::ByteBuf held[2];  // (what of these two is other than it was)
        if (UNLIKELY(of.old)) {
            told = now_of(of, nbt::upgrade::What::kEntity, entity_type::kNames[type], told, held[0]);
            if (entity::Attributes::now(attributes, *of.old, held[1])) attributes = {held[1].data, held[1].len};
        }
        // Numbers that are none put an entity nowhere: such a record is passed over (Entity.load
        // refuses a position that is not finite).
        if (!(std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(vx) && std::isfinite(vy) &&
              std::isfinite(vz)))
            return true;
        // One that no chunk keeps, of a chunk that an older version wrote: a bolt that stood there as anything else that nothing
        // moved would strike now.
        if (UNLIKELY(never_saved(type)) && !at) return true;
        // EntityStorage.loadEntities -> EntityType.loadEntitiesRecursive(..., LOAD) -> EntityType.create: in peace no
        // monster ("Skipping Entity with id"). Gone for good: a chunk that had entities is written again when it is
        // saved (save_chunk: saved_entities), without it.
        if (UNLIKELY(!can_spawn(type))) {
            LOG_DEBUG("an entity of type %u is not made in peace: passed over", type);
            return true;
        }
        // The dragon of a fight that is over: a server that ended between the writing of the fight's file and of the chunk it
        // died in - or of an older copy of it - has it here, alive. (Not one that comes from another dimension.)
        if (UNLIKELY(fight_ != nullptr) && !at && fight_->killed && fight_->has_dragon && fight_->dragon == uuid) {
            LOG_DEBUG("the dragon of the fight is dead (%s): passed over", text::uuid_string(uuid).c_str());
            return true;
        }
        // PersistentEntitySectionManager.addEntity: "if (!addEntityUuid(entity)) return false" - a UUID is in the level once,
        // and the second that comes with it is not added ("UUID of added entity already exists"): one that two chunks kept,
        // as when a server ended between the writing of the one it left and of the one it went to.
        if (UNLIKELY(ents_.find(uuid) != kNone)) {
            LOG_WARN("an entity of type %u is here already (%s): passed over", type, text::uuid_string(uuid).c_str());
            // (The fight's dragon as it was at another time: these bytes are to go, too.)
            if (UNLIKELY(fight_ != nullptr) && !at && fight_->has_dragon && fight_->dragon == uuid)
                dragon_kept(chunk_key(floor_int(x) >> 4, floor_int(z) >> 4), true, false);
            twin_read_ = true;
            return true;
        }
        if (record == kItem) {
            if (type != entity_type::kItem || stack.empty()) return true;
            slot = add_item(uuid, yaw, std::move(stack), x, y, z, vx, vy, vz, 0, 0, 0);
            set_item_state(slot, delay, age, health);
        } else if (record == kFalling) {
            // A state that is none falls as nothing, and is gone with its first tick (BlockState.CODEC's default
            // would be sand: here a file is not trusted that far).
            if (type != entity_type::kFallingBlock || falling_state >= world::state::kCount) return true;
            slot = add_falling(uuid, static_cast<world::BlockState>(falling_state), x, y, z, falling_time, false);
            const u32 row = ents_.by_slot(slot);
            ents_.vx[row] = vx, ents_.vy[row] = vy, ents_.vz[row] = vz;
            tracker_.created_with_velocity(row);
            falling_[slot].drop_item = (falling_flags & kDropItem) != 0;
            falling_[slot].cancel_drop = (falling_flags & kCancelDrop) != 0;
        } else if (record == kOrb || type == entity_type::kExperienceOrb) {
            // (A count that is none is one, as ExperienceOrb reads it; an age past its end ends it with its first
            // tick, and one below nought has as much longer. One that was kept before orbs were anything here - a record of
            // the kind "other" - is worth nothing, as a tag without its numbers makes it.)
            if (type != entity_type::kExperienceOrb) return true;
            slot = add_orb(uuid, yaw, x, y, z, vx, vy, vz, orb_value, orb_count > 0 ? orb_count : 1, orb_age, orb_health);
        } else if (record == kShot || shot_kind(type) != kNoShot) {
            // (Of a type that flies here no more: passed over. What its numbers say is held to what they can
            // be. One that was kept before anything flew here - a record of the kind "other", which hung where
            // a command had put it - is what a tag without its entries makes it, and flies from now on.)
            if (shot_kind(type) == kNoShot || shot_state >= world::state::kCount) return true;
            if (stack.empty()) stack = default_shot_item(shot_kind(type));
            const double velocity[3] = {vx, vy, vz};
            slot = add_shot(type, uuid, x, y, z, velocity, yaw, pitch, std::move(stack), kNone);
            const u32 row = ents_.by_slot(slot);
            Shot& s = shots_[slot];
            s.has_owner = (shot_flags & kShotOwner) != 0, s.owner_uuid = shot_owner;
            s.left_owner = (shot_flags & kShotLeftOwner) != 0, s.has_been_shot = (shot_flags & kShotHasBeenShot) != 0;
            this->shot_owner(slot);  // (found now, if it is here)
            if (arrow_kind(s.kind)) {
                s.arrow.in_ground = (shot_flags & kShotInGround) != 0;
                s.arrow.has_last_state = (shot_flags & kShotLastState) != 0;
                s.arrow.last_state = static_cast<world::BlockState>(shot_state);
                s.arrow.life = shot_life, s.arrow.shake = shot_shake;
                s.pickup = shot_pickup <= kPickupCreativeOnly ? shot_pickup : static_cast<u8>(kPickupDisallowed);
                s.base_damage = std::isfinite(shot_damage) ? shot_damage : 2.0;
                s.weapon = std::move(weapon);
                ents_.set_arrow_flag(row, entity::shot::kInGround, s.arrow.in_ground);
                ents_.set_arrow_flag(row, entity::shot::kCritical, (shot_flags & kShotCritical) != 0);
            } else if (s.kind == kShotBullet) {
                // (What its numbers say is held to what they can be: a way that is one, a steering that is a number.)
                s.target = {bullet_target, 0, (bullet_flags & 1) != 0};
                s.dir = (bullet_flags & 2) && bullet_dir < 6 ? bullet_dir : static_cast<u8>(kNoBulletDir);
                s.steps = bullet_steps;
                for (u32 a = 0; a < 3; ++a) s.steer[a] = std::isfinite(bullet_steer[a]) ? bullet_steer[a] : 0.0;
            }
        } else if (type == entity_type::kAreaEffectCloud || type == entity_type::kOminousItemSpawner) {
            slot = type == entity_type::kAreaEffectCloud ? add_cloud(uuid, x, y, z, yaw, pitch)
                                                         : add_item_spawner(uuid, x, y, z, yaw, pitch);
            const u32 row = ents_.by_slot(slot);
            ents_.vx[row] = vx, ents_.vy[row] = vy, ents_.vz[row] = vz;
            tracker_.created_with_velocity(row);
        } else if (type == entity_type::kLightningBolt) {
            slot = add_bolt(uuid, x, y, z, yaw, pitch);  // (one that a command sent here from another dimension: a new one)
        } else {
            entity::Store::Moves moved;
            const u32 row = tracker_.spawn(type, false, uuid, x, y, z, yaw, pitch, moved);
            slot = ents_.slot[row];
            ents_.vx[row] = vx, ents_.vy[row] = vy, ents_.vz[row] = vz;
            tracker_.created_with_velocity(row);
            const u8 mover = gp::kEntity[type].mover;
            if (record == kTnt && type == entity_type::kTnt) {
                ents_.fuse[row] = 80;  // PrimedTnt.DEFAULT_FUSE_TIME, the value a client assumes: any other is sent
                ents_.set_fuse(row, static_cast<i16>(fuse));
                tnt_.push_back(slot);
                start_ticking(slot, gp::kMoverTnt);
            } else if (mover == gp::kMoverLiving || mover == gp::kMoverArmorStand || mover == gp::kMoverDragon) {
                start_ticking(slot, mover);
                enter_push_grid(slot, x, z, entity_type::kInfo[type].width);
            } else if (entity_type::kInfo[type].living) {
                keep_untickable(slot);
                enter_still_grid(slot, x, z, entity_type::kInfo[type].width);
                attr_pending_.push_back(ents_.handle(row));  // nothing ticks it: Game::refresh_pending_attributes
            } else if (entity::is_attached(type)) {
                // (Entity.load: in the block that holds its place, until its tag says which. Of a record from before anything
                // hung here, that says nothing: the way such a tag is read.)
                hang(slot, {floor_int(x), floor_int(y), floor_int(z)},
                     told.empty() && entity::is_frame(type) ? u32{world::kDown} : 3u);
            } else if (type == entity_type::kEndCrystal) {
                crystal_made(slot);
            } else if (type == entity_type::kEvokerFangs) {
                fangs_made(slot);
            } else if (entity::is_hull(type)) {
                vehicle_made(slot);
            } else if (type != entity_type::kItem) {
                enter_still_grid(slot, x, z, entity_type::kInfo[type].width);  // (what nothing moves: Game::summon)
            }
            if (UNLIKELY(entity::is_horse(type))) horse_made(slot);
            if (UNLIKELY(type == entity_type::kPufferfish)) ents_.make_cold(row);  // (Game::summon)
        }
        if (slot == kNone) return true;
        // Its attributes, before what a tag said of it: its health is held to what they allow. (Of a class that reads something
        // of its tag ahead of them - how large a cube is, which sets some -, behind that: the tag takes them along.)
        const bool along = hooks_of(type).loading != nullptr && !told.empty();
        if (!along) take_kept_attributes(slot, attributes);
        // What nothing here moves has the flag (Game::summon); what moves has it from a tag, and
        // its body then falls no more (Entity.getGravity).
        // (...but what flies and was kept before anything flew, a cloud, what hangs over a trial spawner's players, and a boat or
        // a cart that was kept before those had a tick - by version 7: it had the flag only because nothing moved it. Nor of a
        // crystal, an evoker's fangs, or of what hangs on a block, of before they were anything here - its record says nothing of
        // what it shows.)
        if ((flags & kNoGravity) &&
            !(record == kOther && (shot_kind(type) != kNoShot || is_cloud(slot) || is_item_spawner(slot) ||
                                   (version < 8 && entity::is_hull(type)))) &&
            !((type == entity_type::kEndCrystal || type == entity_type::kEvokerFangs || entity::is_attached(type)) &&
              told.empty()))
            take_gravity(slot);
        if (told.empty()) {
            // A record that says nothing is a tag with no keys - and what that reads as is not always what a new one is: an
            // anger that is over, -1, where one that nothing was loaded into has 0.
            loaded_without_tag(slot);
            if (is_cloud(slot)) load_cloud(slot, {});
        } else {  // what a tag once said of it: read as a command's tag is
            nbt::Doc doc;
            EntityTag tag;
            std::string why;
            if (doc.parse(told, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
                read_entity_tag(type, doc.root(), tag, why)) {
                if (!entity::is_attached(type)) tag.item = {};  // (of the tag only what is cold: the rest has its record)
                if (ahead != 0) rebase(tag, ahead);
                if (at) tag.hung.has_pos = false;  // (one that hangs is where it is put: teleportSetPosition)
                if (along) tag.kept_attributes = attributes;
                if (is_shot(slot)) shot_told(slot, tag);
                if (record == kFalling) {  // (whether it drops its record says; what it hurts, only where it does)
                    tag.drop_item = falling_[slot].drop_item, tag.cancel_drop = falling_[slot].cancel_drop;
                    falling_told(slot, tag);
                }
                CloudTag cloud = std::move(tag.cloud);
                ItemSpawnerTag item_spawner = std::move(tag.item_spawner);
                apply_entity_tag(slot, std::move(tag));
                if (is_cloud(slot)) load_cloud(slot, std::move(cloud));
                if (is_item_spawner(slot)) load_item_spawner(slot, std::move(item_spawner));
            }
        }
        const u32 row = ents_.by_slot(slot);
        // Entity.load: "setYHeadRot(getYRot()); setYBodyRot(getYRot())" - of one whose body is at nought until then, so that a
        // goat's head goes only so far from there. And of one from another dimension, which is loaded as it was before it is put
        // where it goes: "setYRot(...); setYHeadRot(...)" (teleportSetPosition) - its body stays as it was turned.
        ai::Mind* const mind = mind_of(slot);
        if (mind) mind->body_yaw = 0.0f;
        set_head_yaw(row, kept_yaw);
        if (mind) mind->body_yaw = kept_yaw;
        if (at) set_head_yaw(row, yaw);
        tracker_.created_turned(row);
        if (flags & kOnGround) ents_.flags[row] |= entity::flag::kOnGround;
        tracker_.created_on_ground(row);
        if (slot < movers_.size() && movers_[slot].kind != gp::kMoverNone) {
            movers_[slot].body.fall_distance = fall;
            movers_[slot].body.on_ground = (flags & kOnGround) != 0;
        }
    }
    return true;
}

// The attributes of a record of an entity (entity::Attributes::save), onto the entity that is made of it.
// (AttributeMap.apply: all of them are dirty - whoever sees it is told again.)
void Game::take_kept_attributes(u32 slot, std::span<const u8> kept) {
    if (kept.empty()) return;
    Reader r(kept);
    if (!ents_.attrs.load(slot, r) || !r.done()) LOG_ERROR("an entity's attributes are not ones this server reads");
    attributes_loaded(ents_.by_slot(slot));
}

// The entities of the chunks the upkeep pass picked (Chunk::unloading) - or, with `all`, of every
// loaded chunk - by chunk: what write_entities walks. Entity.shouldBeSaved: who rides goes with what it sits on, whichever
// chunk it is over itself, and what one player rides goes with that player - from when its file has it (file_has_vehicle).
void Game::collect_entities(bool all) {
    entities_at_.clear();
    const u32 n = ents_.size();
    for (u32 row = static_cast<u32>(players_.size()); row < n; ++row) {
        if (UNLIKELY(ents_.mounted(row))) {
            if (is_passenger(row)) continue;
            if (const u32 pi = only_player_on(ents_.slot[row]); pi != kNone && file_has_vehicle(pi)) continue;
        }
        const i32 cx = chunk_of(ents_.x[row]), cz = chunk_of(ents_.z[row]);
        const world::Chunk* c = world_.find(cx, cz);
        if (!c || !(all || c->unloading)) continue;
        entities_at_.push_back({chunk_key(cx, cz), ents_.slot[row]});
    }
    std::sort(entities_at_.begin(), entities_at_.end(),
              [](const EntityAt& a, const EntityAt& b) { return a.chunk != b.chunk ? a.chunk < b.chunk : a.slot < b.slot; });
}

}  // namespace server
