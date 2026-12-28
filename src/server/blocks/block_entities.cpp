// SPDX-License-Identifier: GPL-3.0-or-later
// Blocks that are more than a state: chests - of wood and of copper -, the barrel, the furnace,
// the smoker and the blast furnace (block entities) and the crafting table (a menu without
// one). What happens around a block when it changes is server/blocks/block_updates.cpp.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   BaseContainerBlockEntity.preRemoveSideEffects, Containers.dropContents
//   ChestBlock (updateShape, tick, useWithoutItem, combine, isChestBlockedAt), DoubleBlockCombiner,
//   CopperChestBlock (chestCanConnectTo, getLeastOxidizedChestOfConnectedBlocks, updateShape),
//   WeatheringCopperChestBlock.randomTick,
//   ChestBlockEntity + ContainerOpenersCounter (who has it open: the lid, the sound, the recount)
//   BarrelBlock, BarrelBlockEntity (the same count; `open` and its own sounds instead of a lid)
//   AbstractFurnaceBlock / FurnaceBlock, SmokerBlock, BlastFurnaceBlock.openContainer,
//   CraftingTableBlock, TntBlock.useItemOn
//   ServerPlayer.openMenu / closeContainer / doCloseContainer, the stillValid of each menu
//   ServerLevel.blockEvent / runBlockEvents
// What a block entity holds and how a furnace burns is server/blocks/block_entity.cpp; what a click in
// a menu does is server/items/inventory.cpp.
//
// What is NOT here:
//   * ContainerOpenersCounter counts by a box around the chest; here a player who is no spectator counts while its
//     menu is open on the chest - and that closes when it walks away (stillValid). A copper golem
//     counts as it does there (Game::golems_at_chest).
#include <algorithm>
#include <cstring>

#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
#include "server/commands/command.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"
#include "server/items/loot_level.hpp"
#include "server/mobs/piglins.hpp"
#include "server/records/criteria.hpp"
#include "text/component.hpp"
#include "text/text.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace be_type = proto::gen::block_entity_type;

namespace {

constexpr i32 kRecheckDelay = 5;           // ContainerOpenersCounter.CHECK_TICK_DELAY
constexpr double kBlockEventRange = 64.0;  // ServerLevel.runBlockEvents
constexpr double kMenuReach = 4.0;         // Container.stillValidBlockEntity, AbstractContainerMenu.stillValid
constexpr u8 kEventOpenCount = 1;          // ChestBlockEntity.EVENT_SET_OPEN_COUNT

// ---- ChestBlock's state: facing (north, south, west, east), type, waterlogged
enum : u32 { kSingle, kLeft, kRight };  // ChestType
struct ChestState {
    u32 facing;  // a world::Direction
    u32 type;
    bool waterlogged;
};
// (One layout for every chest - props::chest -, each from its own first state.)
ChestState chest_state(BlockState s) {
    const u32 off = s - world::block_info_of(s).first_state;
    return {world::kNorth + off / props::chest::kFacingStride, off % props::chest::kFacingStride / props::chest::kTypeStride,
            off % props::chest::kTypeStride == 0};
}
BlockState chest_block(const world::BlockInfo& block, const ChestState& c) {
    return static_cast<BlockState>(block.first_state + (c.facing - world::kNorth) * props::chest::kFacingStride +
                                   c.type * props::chest::kTypeStride + (c.waterlogged ? 0 : 1));
}
// (...or an ender chest: the lid that a block event moves - ChestBlockEntity / EnderChestBlockEntity.triggerEvent.)
bool is_chest(BlockState s) {
    const u32 kind = world::block_info_of(s).kind;
    return kind == block_kind::kChest || kind == block_kind::kEnderChest;
}
// ChestBlock.chestCanConnectTo: a chest joins its own block - a copper chest any copper chest
// (CopperChestBlock: #copper_chests).
bool chest_connects(const world::BlockInfo& chest, BlockState to) {
    const world::BlockInfo& other = world::block_info_of(to);
    if (other.kind != block_kind::kChest) return false;
    return copper_chest(chest) ? world::is(to, world::tag::block::kCopperChests) : &chest == &other;
}
// CopperChestBlock.weatherState, as BlockInfo::weather has it: of the chest, or of the chest it
// is without its wax.
u32 chest_age(const world::BlockInfo& copper) {
    return copper.weather ? copper.weather : world::block_info_of(static_cast<BlockState>(copper.alt[2])).weather;
}
// BarrelBlock's state: facing (north, east, south, west, up, down), open.
constexpr u8 kBarrelFacing[6] = {world::kNorth, world::kEast, world::kSouth, world::kWest, world::kUp, world::kDown};
// Direction.getClockWise / getCounterClockWise, for the horizontal ones.
constexpr u32 kClockwise[6] = {0, 0, world::kEast, world::kWest, world::kNorth, world::kSouth};
constexpr u32 kCounterClockwise[6] = {0, 0, world::kWest, world::kEast, world::kSouth, world::kNorth};
// ChestBlock.getConnectedDirection: where the other half of a double chest is.
u32 connected_direction(const ChestState& c) { return c.type == kLeft ? kClockwise[c.facing] : kCounterClockwise[c.facing]; }

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

// Component.translatable(key), as the tag ComponentSerialization.CODEC writes for it.
std::vector<u8> translatable(std::string_view key) {
    base::ByteBuf raw, out;
    nbt::Writer w(raw);
    w.root(nbt::kCompound);
    w.put_string("translate", key);
    w.end_compound();
    nbt::Doc doc;
    if (doc.parse({raw.data, raw.len}) != nbt::Error::kNone || text::transcode(doc.root(), out) != text::Result::kOk)
        std::abort();
    return {out.data, out.data + out.len};
}

}  // namespace

// The titles of the menus, once: BaseContainerBlockEntity.getDefaultName, ChestBlock's
// "container.chestDouble", CraftingTableBlock.CONTAINER_TITLE.
void Game::init_titles() {
    title_chest_ = translatable("container.chest");
    title_double_chest_ = translatable("container.chestDouble");
    title_furnace_ = translatable("container.furnace");
    title_crafting_ = translatable("container.crafting");
    title_anvil_ = translatable("container.repair");
    for (u32 i = 0; i < kStationCount; ++i) title_stations_[i] = translatable(station_title(i));
    title_barrel_ = translatable("container.barrel");
    title_smoker_ = translatable("container.smoker");
    title_blast_furnace_ = translatable("container.blast_furnace");
    title_hopper_ = translatable("container.hopper");
    title_dropper_ = translatable("container.dropper");
    title_dispenser_ = translatable("container.dispenser");
    title_crafter_ = translatable("container.crafter");
    title_shulker_box_ = translatable("container.shulkerBox");
    title_ender_chest_ = translatable("container.enderchest");  // EnderChestBlock.CONTAINER_TITLE
    title_brewing_ = translatable("container.brewing");
    title_lectern_ = translatable("container.lectern");
    title_beacon_ = translatable("container.beacon");
    title_enchanting_ = translatable("container.enchant");  // EnchantingTableBlockEntity.DEFAULT_NAME
}

// ---------------------------------------------------------------------------- blocks changing

// ChestBlock.updateShape: what the chest `state` becomes when its neighbour in direction `dir`
// is `neighbour`. (A waterlogged one would ask for a tick of its water: there are no fluid ticks.)
BlockState Game::chest_update_shape(BlockState state, u32 dir, BlockState neighbour) const {
    const world::BlockInfo& block = world::block_info_of(state);
    ChestState c = chest_state(state);
    const bool horizontal = dir >= world::kNorth;
    const bool connects = chest_connects(block, neighbour);
    if (connects && horizontal) {
        // A single chest joins the half that was just placed against it.
        const ChestState n = chest_state(neighbour);
        if (c.type == kSingle && n.type != kSingle && c.facing == n.facing && connected_direction(n) == world::opposite(dir))
            c.type = n.type == kLeft ? kRight : kLeft;
    } else if (connected_direction(c) == dir) {
        c.type = kSingle;  // the other half is gone
    }
    // CopperChestBlock.updateShape: a half takes the block of its other half - the one that was
    // placed against it (already the less weathered of the two), or the one that just weathered.
    if (connects && copper_chest(block) && c.type != kSingle && connected_direction(c) == dir)
        return chest_block(world::block_info_of(neighbour), c);
    return chest_block(block, c);
}

// WeatheringCopperChestBlock.randomTick: not the right half of a pair, and not while somebody has
// it open (ChestBlockEntity.getEntitiesWithContainerOpen - of a pair, both halves count the same).
bool Game::copper_chest_may_weather(BlockState state, BlockPos pos) const {
    if (chest_state(state).type == kRight) return false;
    const world::BlockEntityRef* be = world_.block_entity(pos.x, pos.y, pos.z);
    // (One that is missing nobody has opened.)
    return !be || (be->data & kOpaqueBlockEntity) || chests_[be->data].open == 0;
}

// ChestBlock.getConnectedBlockPos, of a chest that is half of a pair: where the other half is.
bool Game::chest_other_half(BlockState state, BlockPos pos, BlockPos& other) const {
    const ChestState c = chest_state(state);
    if (c.type == kSingle) return false;
    other = step(pos, connected_direction(c));
    return true;
}

// DoubleBlockCombiner.combineWithNeigbour: the same block, the other type, the same facing. (`/setblock ... strict`, a structure,
// a layer of a flat world and an old world have halves beside what is none: each is a single chest.)
bool Game::is_other_half(BlockState state, BlockPos other) const {
    const BlockState beside = world_.block(other.x, other.y, other.z);
    if (world::block_of(beside) != world::block_of(state)) return false;
    const ChestState c = chest_state(state), o = chest_state(beside);
    return o.type != kSingle && o.type != c.type && o.facing == c.facing;
}

// ChestBlock.isChestBlockedAt: something solid on top keeps the lid shut (isBlockedChestByBlock), or a cat that sits there
// (isCatSittingOnChest) - in the block above it, told to or not (isInSittingPose). (Of a chest alone: an ender chest asks for the
// block only.)
bool Game::chest_blocked(BlockPos pos) const {
    if (world::flags_of(world_.block(pos.x, pos.y + 1, pos.z)) & world::state::kRedstoneConductor) return true;
    if (LIKELY(type_count(entity_type::kCat) == 0)) return false;
    const world::Aabb over{{static_cast<double>(pos.x), static_cast<double>(pos.y + 1), static_cast<double>(pos.z)},
                           {static_cast<double>(pos.x + 1), static_cast<double>(pos.y + 2), static_cast<double>(pos.z + 1)}};
    const double reach = static_cast<double>(push_half_width_);
    bool sat_on = false;
    push_grid_.for_each(push_cell_of(over.min[0] - reach), push_cell_of(over.min[2] - reach), push_cell_of(over.max[0] + reach),
                        push_cell_of(over.max[2] + reach), [&](u32 slot) {
                            const u32 row = ents_.by_slot(slot);
                            if (row == kNone || ents_.type[row] != entity_type::kCat || !sits(row)) return;
                            sat_on |= world::intersects(over, box_of(row));
                        });
    return sat_on;
}

// RandomizableContainer.getLootTable() != null: the chest is still to be filled.
bool Game::has_loot_table(u32 chest) const {
    if (LIKELY(chests_[chest].keep == kNone)) return false;  // (asked of every hopper in every tick: no Doc is made for that)
    nbt::Doc doc;
    return static_cast<bool>(kept_entry(chests_[chest].keep, "LootTable", doc));
}

// RandomizableContainerBlockEntity.canOpen says no to a spectator while the chest names its table:
// looking would fill it. ServerPlayer.openMenu, of a menu nobody made, tells a spectator why.
Game::Used Game::cannot_watch(u32 pi) {
    system_message(pi, text::Text::translatable("container.spectatorCantOpen").color(text::Color::kRed), true);
    return Used::kSuccess;
}

// RandomizableContainer.unpackLootTable: a chest that names a loot table is filled from it, once -
// by the table's seed, or without one by the world's sequence of that table (LootContext.Builder:
// MinecraftServer.getRandomSequence) - and names none from then on. A table that does not exist fills nothing
// (LootTable.EMPTY). One that is no row of the jar's containers' - a data pack's, or a block's - is run by Tables::fill.
//
// A table that makes a map has to know where the map leads, and that is a search (server/items/maps.cpp):
// which maps the table makes is found by running it dry, the searches go to a worker, and the chest
// is filled when they are back - this answers false until then.
bool Game::unpack_loot(u32 chest, bool spilling, u32 slots, u32 by, u32 finder) {
    Chest& c = chests_[chest];
    if (c.keep == kNone) return true;
    nbt::Doc doc;
    const nbt::Tag named = kept_entry(c.keep, "LootTable", doc);
    if (!named) return true;
    const std::string name = nbt::to_utf8(named.str());
    const nbt::Tag seeded = doc.root().get("LootTableSeed");
    const i64 seed = seeded.numeric() ? seeded.as_long() : 0;
    const proto::BlockPos pos{c.x, c.y, c.z};
    MapWork* work = find_map_work(pos);
    if (work && !same_loot(*work, name, seed)) {  // (another chest stands there now)
        erase_map_work(work);
        work = nullptr;
    }
    // "if (player != null) CriteriaTriggers.GENERATE_LOOT.trigger(player, lootTable)": of whoever asks first, in that tick,
    // though a chest that waits for its maps is filled later - by when it may be another's click, or the chest gone.
    const bool asked_before = work != nullptr;
    const i32 table = loot::chest_table(name);
    const LootTable* const other = Tables::named(*this, name, table >= 0);
    if (UNLIKELY(other != nullptr)) {
        if (Tables::chest_waits(*this, pos) && !spilling) return false;  // (where its maps lead is looked for)
        if (slots == 0) slots = container_size(world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind);
        // (Of one that has waited for its maps that has been said: Tables::found.)
        if (finder != kNone && !Tables::again(*this)) Criteria::player_generates_container_loot(*this, finder, name);
        loot::Params given;
        given.middle_of(pos);
        if (finder != kNone) given.self = finder, given.luck = luck_of(finder);
        if (!Tables::fill(*this, *other, seed, given, c.items, slots, spilling ? nullptr : &pos, by)) {
            // (Too many maps were made of late: whoever reads it by itself is told when there is room - below.)
            if (by == kNone && !c.waits && !Tables::chest_waits(*this, pos)) c.waits = true, loot_waits_.push_back(chest);
            return false;
        }
        forget_loot_table(c, doc);
        if (!spilling) container_changed(pos);
        return true;
    }
    // "if (!generateStructures) return null": in a world without structures a map leads nowhere, and is not asked about
    if (!work && table >= 0 && loot::makes_maps(static_cast<u32>(table)) && noise_generator_ && noise_generator_->has_starts() &&
        !locating_.stopped) {
        // Each of its maps is a search, and there for good. Where too many were made of late it is as while one is looked
        // for: the container keeps its table, and whoever asks again finds it as it was. (One that is on its way out is not
        // asked again: what its maps lead to is not looked for.)
        MapThrottle& made = by != kNone ? players_[by].maps_made : chest_maps_;
        if (!made.spent(tick_)) {
            std::vector<u32> rows;
            ItemStack scratch[Chest::kSlots];
            fill_loot(name, seed, loot::Params().middle_of(pos), scratch, nullptr, &rows);
            if (!rows.empty()) {
                made.take(tick_, static_cast<u32>(rows.size()) * (by != kNone ? MapThrottle::kPlayer : MapThrottle::kWorld));
                work = begin_map_work(pos, name, seed, std::move(rows));
            }
        } else if (!spilling) {
            // (A player clicks again. What reads it by itself does so when something changes, and may never again.)
            if (by == kNone && !c.waits) c.waits = true, loot_waits_.push_back(chest);
            return false;
        }
    }
    if (finder != kNone && !asked_before) Criteria::player_generates_container_loot(*this, finder, name);
    if (work && !map_work_done(*work)) {
        if (spilling) spill_map_work(*work);
        return false;
    }
    forget_loot_table(c, doc);
    // (LootTable.fill takes the container's own slots: a decorated pot has one, a dispenser nine.)
    if (slots == 0) slots = container_size(world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind);
    fill_loot(name, seed, loot::Params().middle_of(pos), c.items, work, nullptr, slots);
    if (work) erase_map_work(work);
    // (LootTable.fill -> Container.setItem -> setChanged: what reads it hears - unless it is on its way out.)
    if (!spilling) container_changed(pos);
    return true;
}

// setLootTable(null): the rest of what is kept beside it stays. `doc`: what is kept, as it was read.
void Game::forget_loot_table(Chest& c, const nbt::Doc& doc) {
    base::ByteBuf rest;
    nbt::Writer w(rest);
    w.root(nbt::kCompound);
    u32 entries = 0;
    for (const nbt::Tag e : doc.root().entries()) {
        if (e.name() == "LootTable" || e.name() == "LootTableSeed") continue;
        w.put_raw(e.name(), e.type, e.bytes());
        ++entries;
    }
    w.end_compound();
    drop_kept(c.keep);
    if (entries) c.keep = keep_tag({rest.data, rest.len});
    world_.mark_dirty(c.x, c.z);
}

// The containers that had to wait for the dimension's count (unpack_loot): one begins when there is room in it, and whatever
// reads it hears when it is filled (container_changed: a comparator, which read nothing until then).
void Game::begin_waiting_loot() {
    while (!loot_waits_.empty() && !chest_maps_.spent(tick_)) {
        const u32 chest = loot_waits_.front();
        loot_waits_.pop_front();
        // (It may be gone, and another in its place: that one is waiting itself, or it is not.)
        if (!chests_[chest].waits) continue;
        chests_[chest].waits = false;
        unpack_loot(chest);
    }
}

// A player breaks a container that is still to be filled from its loot table. It is filled as it goes (Game::set_block,
// which does not know whose doing that is), and the maps in it are this player's: it is asked for them here.
void Game::loot_will_spill(u32 pi, BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (ref && !(ref->data & kOpaqueBlockEntity) && has_loot_table(ref->data)) unpack_loot(ref->data, true, 0, pi);
}

// LootTable.fill, by what `given` says of who opens it and where it is.
void Game::fill_loot(std::string_view name, i64 seed, const loot::Params& given, ItemStack* slots, MapWork* work,
                     std::vector<u32>* dry, u32 size, bool one) {
    const i32 table = loot::chest_table(name);
    if (const LootTable* const other = Tables::named(*this, name, table >= 0); UNLIKELY(other != nullptr)) {
        if (!one) {
            Tables::fill(*this, *other, seed, given, slots, size);
            return;
        }
        std::vector<ItemStack> made;  // "switch (loot.size()) { case 0: ItemStack.EMPTY; default: loot.getFirst() }"
        Tables::roll(*this, *other, LootDraws::kSeed, given, seed, made, true);
        if (!made.empty()) slots[0] = made.front();
        return;
    }
    if (table < 0) return;
    static const ItemStack kNoTool;
    // The source: of the seed, or the world's sequence of the table - as far as it has come, and (but
    // for a dry run) further from now on.
    // The world's sequences are the server's (server/shared.hpp): held from here until the table has
    // run - and the maps it makes on the way have their numbers.
    std::optional<Shared::Held> held;
    RandomSequence* kept_sequence = nullptr;
    worldgen::Seed128 begun{0, 0};
    if (seed == 0) {
        held.emplace(shared_);
        if (!dry) {
            kept_sequence = &held->sequence(name);
            begun = {kept_sequence->lo, kept_sequence->hi};
        } else {
            begun = held->peek_sequence(name);
        }
    }
    struct Filling {
        worldgen::LegacyRandom legacy;
        worldgen::XoroshiroRandom sequence;
        bool by_sequence;
        Game* game;
        MapWork* work;
        std::vector<u32>* dry;
        u32 maps = 0;  // how many the table has asked for
    } run{worldgen::LegacyRandom(seed), worldgen::XoroshiroRandom(begun.lo, begun.hi), seed == 0, this, work, dry};
    loot::Context ctx{world::kAir,
                      &kNoTool,
                      false,
                      &run,
                      [](void*, i32) { return world::kAir; },
                      [](void* user) {
                          Filling& r = *static_cast<Filling*>(user);
                          return r.by_sequence ? r.sequence.next_float() : r.legacy.next_float();
                      },
                      [](void* user, u32 bound) {
                          Filling& r = *static_cast<Filling*>(user);
                          const i32 b = static_cast<i32>(bound);
                          return static_cast<u32>(r.by_sequence ? r.sequence.next_int(b) : r.legacy.next_int(b));
                      }};
    ctx.next_bool = [](void* user) {
        Filling& r = *static_cast<Filling*>(user);
        return r.by_sequence ? r.sequence.next_boolean() : r.legacy.next_boolean();
    };
    ctx.biome = biome_at(floor_int(given.origin[0]), floor_int(given.origin[1]), floor_int(given.origin[2]));
    // ExplorationMapFunction: the place its map leads to was found before the table is run (and a dry
    // run only says that it will be asked for).
    ctx.make_map = [](void* user, u32 map, const ItemStack& stack) {
        Filling& r = *static_cast<Filling*>(user);
        const u32 asked = r.maps++;
        if (r.dry) {
            r.dry->push_back(map);
            return stack;
        }
        return r.work ? r.game->loot_map(stack, map, asked, *r.work) : stack;
    };
    if (one) {
        // LootTable.getRandomItems: "switch (loot.size())" - none: nothing; else the first.
        loot::Drop made[loot::kMaxDrops];
        if (loot::table_loot(ctx, loot::chest_table_row(static_cast<u32>(table)), made) > 0 && made[0].item != 0 &&
            made[0].count > 0) {
            const ItemStack stack = loot::stack_of(made[0]);
            slots[0] = stack.with_count(std::min(static_cast<u32>(made[0].count), stack.max_stack()));
        }
    } else {
        loot::fill(ctx, static_cast<u32>(table), slots, size);
    }
    if (kept_sequence) kept_sequence->lo = run.sequence.lo, kept_sequence->hi = run.sequence.hi;
}

// LevelReader.getBiome(pos): BiomeManager.getBiome - the cell the block is nearest to, by the
// world's seed as clients know it - of the chunk that cell is in. (Of a chunk that is not here the generator
// answers, as in vanilla (getUncachedNoiseBiome) - but beside one that is: there the block's own does, with the cell brought into
// it.)
u16 Game::biome_at(i32 x, i32 y, i32 z) const { return biome_of_cell(worldgen::zoom_cell(zoom_seed_, x, y, z), x, z); }

// BiomeManager.getNoiseBiomeAtPosition: the cell of four blocks the block is in, as it is - what an
// environment attribute that is not blended between biomes asks (EnvironmentAttributeSystem).
u16 Game::noise_biome_at(i32 x, i32 y, i32 z) const { return biome_of_cell({x >> 2, y >> 2, z >> 2}, x, z); }

// The biome of a cell, for a block at (x, z).
u16 Game::biome_of_cell(worldgen::QuartCell cell, i32 x, i32 z) const {
    const world::Chunk* chunk = world_.find(cell.x >> 2, cell.z >> 2);
    if (!chunk) {
        chunk = world_.find(x >> 4, z >> 4);
        if (!chunk) return noise_generator_ ? noise_generator_->biome(cell.x, cell.y, cell.z) : own_biome();
        cell.x = std::clamp(cell.x, (x >> 4) * 4, (x >> 4) * 4 + 3), cell.z = std::clamp(cell.z, (z >> 4) * 4, (z >> 4) * 4 + 3);
    }
    // ChunkAccess.getNoiseBiome: the cell's height brought into the chunk's
    const i32 lowest = world_.min_y() >> 2, highest = lowest + static_cast<i32>(world_.sections()) * 4 - 1;
    const i32 qy = std::clamp(cell.y, lowest, highest);
    const u32 section = static_cast<u32>((qy - lowest) >> 2);
    if (chunk->biomes && chunk->biomes[section].count != 0) {
        const world::BiomeSection& b = chunk->biomes[section];
        return b.palette[b.index[(qy & 3) << 4 | (cell.z & 3) << 2 | (cell.x & 3)]];
    }
    return chunk->biome_of(section);
}

// Containers.dropContents: every stack falls out in pieces of 10 to 30, all pieces of a stack
// from one random place inside the block, each tossed its own way (RandomSource.triangle).
void Game::drop_contents(BlockPos pos, ItemStack* items, u32 n) {
    constexpr double kItemWidth = 0.25, kRange = 1.0 - kItemWidth, kHalf = kItemWidth / 2.0;
    constexpr double kSpread = 0.11485000171139836;
    const auto triangle = [&](double mean) { return mean + kSpread * (random_double() - random_double()); };
    for (u32 i = 0; i < n; ++i) {
        ItemStack stack = items[i].take();
        if (stack.empty()) continue;
        const double x = pos.x + random_double() * kRange + kHalf;
        const double y = pos.y + random_double() * kRange;
        const double z = pos.z + random_double() * kRange + kHalf;
        while (!stack.empty()) {
            ItemStack piece = stack.split(random_int(21) + 10);
            const double vx = triangle(0.0), vy = triangle(0.2), vz = triangle(0.0);
            spawn_item(std::move(piece), x, y, z, vx, vy, vz, 0);  // no pick-up delay
        }
    }
}

namespace {

// ChestBlock.candidatePartnerFacing: the facing of a single chest in direction `dir` of `at`, ~0 without one.
u32 partner_facing(const world::Dimension& w, const world::BlockInfo& block, BlockPos at, u32 dir) {
    const BlockPos n = step(at, dir);
    const BlockState s = w.block(n.x, n.y, n.z);
    if (!chest_connects(block, s)) return ~0u;
    const ChestState c = chest_state(s);
    return c.type == kSingle ? c.facing : ~0u;
}
// ChestBlock.getChestType(level, pos, facing)
u32 chest_type(const world::Dimension& w, const world::BlockInfo& block, BlockPos at, u32 facing) {
    if (facing == partner_facing(w, block, at, kClockwise[facing])) return kLeft;
    return facing == partner_facing(w, block, at, kCounterClockwise[facing]) ? kRight : kSingle;
}
// CopperChestBlock.getLeastOxidizedChestOfConnectedBlocks: half of a pair is the block of
// the less weathered of the two - and of neither's wax, if only one of them has any.
BlockState least_weathered(const world::Dimension& w, const world::BlockInfo& block, const ChestState& c, BlockPos at) {
    if (c.type != kSingle && copper_chest(block)) {
        const BlockPos n = step(at, connected_direction(c));
        const world::BlockInfo& other = world::block_info_of(w.block(n.x, n.y, n.z));
        if (other.kind == block_kind::kChest && copper_chest(other)) {
            const bool waxed = block.alt[2] != 0, other_waxed = other.alt[2] != 0;
            const world::BlockInfo& mine =
                waxed && !other_waxed ? world::block_info_of(static_cast<BlockState>(block.alt[2])) : block;
            const world::BlockInfo& theirs =
                other_waxed && !waxed ? world::block_info_of(static_cast<BlockState>(other.alt[2])) : other;
            return chest_block(chest_age(block) <= chest_age(other) ? mine : theirs, c);
        }
    }
    return chest_block(block, c);
}

}  // namespace

// CopperChestBlock.getFromCopperBlock, of the chest a block of copper becomes (`block`: Game::try_spawn_golem has which):
// turned as it is told, and half of a pair where it stands beside one.
BlockState Game::copper_chest_at(const world::BlockInfo& block, u32 facing, BlockPos at) const {
    return least_weathered(world_, block, {facing, chest_type(world_, block, at, facing), false}, at);
}

// ChestBlock.getStateForPlacement: a chest faces the one who places it, and joins a single chest
// beside it that faces the same way - or, placed sneaking against the side of one, that one.
BlockState Game::chest_for_placement(u32 pi, const world::BlockInfo& block, BlockPos at, u32 face) const {
    // Waterlogged when it replaces a water source. (There is no water yet; the rule is the block's.)
    const BlockState replaced = world_.block(at.x, at.y, at.z);
    ChestState c{world::opposite(horizontal_direction(ents_.yaw[pi])), kSingle,
                 world::state::fluid_legacy_of(replaced) == gen::block::kWater && replaced != world::kAir};
    const bool sneaking = players_[pi].shift;  // BlockPlaceContext.isSecondaryUseActive
    const bool horizontal_face = face >= world::kNorth;
    if (horizontal_face && sneaking) {
        const u32 facing = partner_facing(world_, block, at, world::opposite(face));
        if (facing != kNone && (facing - world::kNorth) / 2 != (face - world::kNorth) / 2) {  // not along the face's axis
            c.facing = facing;
            c.type = kCounterClockwise[facing] == world::opposite(face) ? kRight : kLeft;
        }
    }
    if (c.type == kSingle && !sneaking) c.type = chest_type(world_, block, at, c.facing);
    return least_weathered(world_, block, c, at);
}

// ---------------------------------------------------------------------------- clicking a block

namespace {
std::span<const u8> nameless(nbt::Tag entry, base::ByteBuf& scratch);
}  // namespace

// BlockState.useItemOn, then (main hand only) useWithoutItem, for the blocks that override one:
// true when the click was the block's (InteractionResult.SUCCESS).
// CakeBlock.eat: a slice of `cake` (which is put at `pos`, a bite smaller) for who may eat ("player.canEat(false)") -
// two of food, "eat(2, 0.1f)" - and the cake is gone with the seventh.
bool Game::eat_cake(u32 pi, BlockPos pos, BlockState cake) {
    Player& p = players_[pi];
    if (!((p.abilities().flags & Abilities::kInvulnerable) || p.food.needs_food())) return false;
    award_stat(pi, stat::gen::kEatCakeSlice);
    if (LIKELY(has_.hunger)) food_eat(p.food, 2, 0.1f);
    const u32 bites = cake - world::block_info_of(cake).first_state;  // (its one property: 0 to 6)
    game_event(events::kEat, pos, pi);
    set_block(pos, bites < 6 ? static_cast<BlockState>(cake + 1) : world::kAir);
    if (bites >= 6) game_event(events::kBlockDestroy, pos, pi);
    return true;
}

Game::Used Game::use_block(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand, u32 face) {
    Player& p = players_[pi];
    // A spectator's click opens what has a menu (BlockState.getMenuProvider) and does nothing
    // else, whichever hand it is of. It needs no key (LockCode.canUnlock), and is none of a chest's openers (startOpen).
    const bool watching = p.spectator();
    if (watching) hand = cb::SwingAnimation::kMainHand;
    const u32 block_kind_now = world::block_info_of(state).kind;
    // "player.openMenu(...); player.awardStat(...)": counted whether it opened or was locked - but not of a spectator, whose
    // click is the game mode's and opens the menu without asking the block. (A click that waits for what is in the block is made
    // again once that is known, and counted then.)
    const auto looked_into = [&](stat::gen::Custom which) {
        if (!watching) award_stat(pi, which);
    };
    // (Every class that overrides getMenuProvider, and every one whose block entity is a MenuProvider: a
    // BaseContainerBlockEntity, a beacon's, a lectern's - an ender chest's is none.)
    if (watching && block_kind_now != block_kind::kCraftingTable && block_kind_now != block_kind::kFurnace &&
        block_kind_now != block_kind::kBarrel && block_kind_now != block_kind::kChest && block_kind_now != block_kind::kHopper &&
        block_kind_now != block_kind::kDropper && block_kind_now != block_kind::kDispenser &&
        block_kind_now != block_kind::kCrafter && block_kind_now != block_kind::kAnvil &&
        block_kind_now != block_kind::kShulkerBox && !station_kind(block_kind_now) &&
        block_kind_now != block_kind::kBrewingStand && block_kind_now != block_kind::kLectern &&
        block_kind_now != block_kind::kBeacon && block_kind_now != block_kind::kEnchantingTable)
        return Used::kPass;
    switch (block_kind_now) {
        case block_kind::kTnt:  // TntBlock.useItemOn: lit by flint and steel or a fire charge, in either hand
            if (held.item() != gen::item::kFlintAndSteel && held.item() != gen::item::kFireCharge) return Used::kPass;
            // TntBlock.prime: "player.gameMode() == ADVENTURE && !itemStack.canBreakBlockInAdventureMode(...)": it is not lit,
            // and the click is its all the same - where TNT goes off at all.
            if (UNLIKELY(tnt_explodes_ && players_[pi].mode == GameType::kAdventure &&
                         !Tables::names_block(*this, held, item::component::kCanBreak, pos, pi)))
                return Used::kSuccess;
            if (!prime_tnt(pos, 80, true, pi)) {
                system_message(pi, text::Text::translatable("block.minecraft.tnt.disabled"), true);  // sendOverlayMessage
                return Used::kPass;
            }
            set_block(pos, world::kAir);
            // The flint and steel wears by one, the charge is used up; either is heard.
            if (held.item() == gen::item::kFlintAndSteel) {
                lighter_sound(pos, false, cb::Sound::kSourcePlayers);
                hurt_and_break(pi, hand, 1);
            } else {
                lighter_sound(pos, true, cb::Sound::kSourceBlocks);
                consume(pi, hand);
            }
            award_stat(pi, stat::used(held.item()));
            return Used::kSuccess;
        case block_kind::kBerryBush:
        case block_kind::kGrowHead:
        case block_kind::kGrowBody: return use_grower(pi, pos, state, held, hand);  // berries, picked (server/blocks/growers.cpp)
        case block_kind::kFlowerPot: return use_pot(pi, pos, state, held, hand);    // server/blocks/pots.cpp
        case block_kind::kGolemStatue: return use_statue(pi, pos, state, held, hand);  // server/blocks/statues.cpp
        case block_kind::kCauldron: return use_cauldron(pi, pos, state, held, hand);   // server/blocks/cauldrons.cpp
        case block_kind::kPumpkin: {                                                   // PumpkinBlock.useItemOn: shears carve it
            if (held.item() != gen::item::kShears) return Used::kPass;
            // The face that was clicked gets the eyes - or, of the top and the bottom, the side its carver stands on.
            const u32 dir =
                face == world::kUp || face == world::kDown ? world::opposite(horizontal_direction(ents_.yaw[pi])) : face;
            // "dropFromBlockInteractLootTable(CARVE_PUMPKIN, ...)": the seeds, out of the face, a little to one side.
            std::vector<ItemStack> seeds;
            block_drops(state, pos, held, true, seeds, loot::kCarvePumpkin, nullptr, pi);
            for (const ItemStack& stack : seeds) {
                const double vx = 0.05 * world::kStepX[dir] + random_double() * 0.02;
                const double vz = 0.05 * world::kStepZ[dir] + random_double() * 0.02;
                spawn_item(stack, pos.x + 0.5 + world::kStepX[dir] * 0.65, pos.y + 0.1, pos.z + 0.5 + world::kStepZ[dir] * 0.65,
                           vx, 0.05, vz, 0, 0);
            }
            play_sound(gen::sound::kBlockPumpkinCarve, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
                       1.0f);
            // (A carved pumpkin's states are its `facing`: north, south, west, east. On snow or iron it is a golem at once.)
            set_block(pos, static_cast<BlockState>(
                               world::block_info_of(static_cast<BlockState>(gen::block::kCarvedPumpkin)).first_state +
                               (dir - world::kNorth)));
            hurt_and_break(pi, hand, 1);
            game_event(events::kShear, pos, pi);
            award_stat(pi, stat::used(gen::item::kShears));
            return Used::kSuccess;
        }
        case block_kind::kCake: {
            // CakeBlock.useItemOn: a candle on a whole cake makes the cake of that candle (server/blocks/candles.cpp).
            if (state == world::block_info_of(state).first_state && item::is_candle(held.item()) &&
                candle_on_cake(pi, pos, held, hand))
                return of_item(Used::kSuccess);
            // ...and anything else is TRY_WITH_EMPTY_HAND: useWithoutItem, which the main hand alone is asked.
            if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
            return eat_cake(pi, pos, state) ? Used::kSuccess : Used::kPass;
        }
        case block_kind::kCandle:
        case block_kind::kCandleCake: return use_candle(pi, pos, state, held, hand);  // server/blocks/candles.cpp
        case block_kind::kDragonEgg:
        case block_kind::kComposter:
        case block_kind::kRespawnAnchor:
        case block_kind::kRedstoneOre:
        case block_kind::kLight: return use_clicked(pi, pos, state, held, hand);  // server/blocks/clicked.cpp
        case block_kind::kShelf:
            return use_shelf(pi, pos, state, world::block_info_of(state), held, hand);  // server/blocks/shelves.cpp
        case block_kind::kDecoratedPot: return use_decorated_pot(pi, pos, held, hand);  // server/blocks/decorated_pots.cpp
        case block_kind::kAnvil: return use_anvil(pi, pos, hand);                       // server/blocks/anvil.cpp
        case block_kind::kStonecutter:
        case block_kind::kLoom:
        case block_kind::kGrindstone:
        case block_kind::kSmithingTable:
        case block_kind::kCartographyTable: return use_station(pi, pos, block_kind_now, hand);  // server/blocks/stations.cpp
        case block_kind::kChiseledBookshelf:
            return use_bookshelf(pi, pos, state, world::block_info_of(state), held, hand);  // server/blocks/bookshelves.cpp
        case block_kind::kEnderChest: return use_ender_chest(pi, pos, hand);                // server/blocks/ender_chests.cpp
        case block_kind::kLectern: return use_lectern(pi, pos, state, held, hand);          // server/blocks/lecterns.cpp
        case block_kind::kBell: return use_bell(pi, pos, state, hand);                      // server/blocks/bells.cpp
        case block_kind::kBeacon: return use_beacon(pi, pos, hand);                         // server/blocks/beacons.cpp
        case block_kind::kEnchantingTable: return use_enchanting_table(pi, pos, hand);      // server/blocks/enchanting.cpp
        case block_kind::kBeehive: return use_hive(pi, pos, state, held, hand);             // server/blocks/hives.cpp
        case block_kind::kCommandBlock: return use_command_block(pi, pos, hand);            // server/blocks/command_blocks.cpp
        case block_kind::kVault: return use_vault(pi, pos, state, held, hand);              // server/blocks/vaults.cpp
        case block_kind::kJigsaw:
        case block_kind::kStructureBlock:
        case block_kind::kTestBlock:
        case block_kind::kTestInstance: return use_game_master(pi, pos, hand);  // server/blocks/game_master.cpp
        case block_kind::kBrewingStand: {  // BrewingStandBlock.useWithoutItem: its menu (server/blocks/brewing.cpp)
            if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
            const world::BlockEntityRef* be = world_.block_entity(pos.x, pos.y, pos.z);
            if (!be || (be->data & kOpaqueBlockEntity)) return Used::kSuccess;
            const u32 id = be->data;
            nbt::Doc kept;
            base::ByteBuf named;
            const nbt::Tag name = kept_entry(chests_[id].keep, "CustomName", kept);
            const std::span<const u8> title = name ? nameless(name, named) : std::span<const u8>(title_brewing_);
            // BaseContainerBlockEntity.createMenu: canOpen, or the rattle
            if (!watching && !unlocks(chests_[id].keep, p.menu.inv.selected_item())) {
                chest_locked(pi, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5,
                             name ? text::Text::encoded(title) : text::Text::translatable("container.brewing"));
                looked_into(stat::gen::kInteractWithBrewingstand);
                return Used::kSuccess;
            }
            open_menu(pi, Menu::Kind::kBrewing, gen::menu::kBrewingStand, title, 0);
            p.open_pos = pos;
            p.open_data[0] = id;
            send_menu(pi);
            looked_into(stat::gen::kInteractWithBrewingstand);
            return Used::kSuccess;
        }
        case block_kind::kJukebox: return use_jukebox(pi, pos, state, held, hand);  // server/blocks/jukeboxes.cpp
        case block_kind::kCampfire:
            return use_campfire(pi, pos, state, world::block_info_of(state), held, hand);  // server/blocks/campfires.cpp
        case block_kind::kCraftingTable:                                                   // CraftingTableBlock.useWithoutItem
            if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
            open_menu(pi, Menu::Kind::kCrafting, gen::menu::kCrafting, title_crafting_, 0);
            p.open_pos = pos;
            looked_into(stat::gen::kInteractWithCraftingTable);
            return Used::kSuccess;
        case block_kind::kFurnace: {  // AbstractFurnaceBlock.useWithoutItem -> openContainer of the three
            if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
            const world::BlockEntityRef* be = world_.block_entity(pos.x, pos.y, pos.z);
            if (!be) return Used::kSuccess;
            if (be->data & kOpaqueBlockEntity) return Used::kSuccess;
            const u32 data = be->data;
            // FurnaceMenu, SmokerMenu, BlastFurnaceMenu: one menu, three types and names of it.
            const item::Cooker cooker = furnaces_[data].type;
            const u32 menu = cooker == item::Cooker::kSmoking    ? gen::menu::kSmoker
                             : cooker == item::Cooker::kBlasting ? gen::menu::kBlastFurnace
                                                                 : gen::menu::kFurnace;
            const std::string_view key = cooker == item::Cooker::kSmoking    ? "container.smoker"
                                         : cooker == item::Cooker::kBlasting ? "container.blast_furnace"
                                                                             : "container.furnace";
            const stat::gen::Custom counted = cooker == item::Cooker::kSmoking    ? stat::gen::kInteractWithSmoker
                                              : cooker == item::Cooker::kBlasting ? stat::gen::kInteractWithBlastFurnace
                                                                                  : stat::gen::kInteractWithFurnace;
            const std::span<const u8> plain = cooker == item::Cooker::kSmoking    ? std::span<const u8>(title_smoker_)
                                              : cooker == item::Cooker::kBlasting ? std::span<const u8>(title_blast_furnace_)
                                                                                  : std::span<const u8>(title_furnace_);
            nbt::Doc kept;
            base::ByteBuf named;
            const nbt::Tag name = kept_entry(furnaces_[data].keep, "CustomName", kept);
            const std::span<const u8> title = name ? nameless(name, named) : plain;
            if (!watching &&
                !unlocks(furnaces_[data].keep,
                         p.menu.inv.selected_item())) {  // BaseContainerBlockEntity.createMenu: canOpen, or the rattle
                chest_locked(pi, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5,
                             name ? text::Text::encoded(title) : text::Text::translatable(key));
                looked_into(counted);
                return Used::kSuccess;
            }
            open_menu(pi, Menu::Kind::kFurnace, menu, title, 0);
            p.open_pos = pos;
            p.open_data[0] = data;
            send_menu(pi);
            looked_into(counted);
            return Used::kSuccess;
        }
        case block_kind::kHopper:
        case block_kind::kDropper:
        case block_kind::kCrafter:
        case block_kind::kDispenser: {  // HopperBlock / DispenserBlock / CrafterBlock.useWithoutItem: its menu - five slots, or
                                        // three by three
            if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
            const world::BlockEntityRef* be = world_.block_entity(pos.x, pos.y, pos.z);
            if (!be || (be->data & kOpaqueBlockEntity)) return Used::kSuccess;
            const u32 id = be->data;
            const bool hopper = block_kind_now == block_kind::kHopper;
            const bool crafter = block_kind_now == block_kind::kCrafter;
            const auto counted = [&] {  // (CrafterBlock.useWithoutItem counts nothing)
                if (crafter) return;
                looked_into(hopper                                   ? stat::gen::kInspectHopper
                            : block_kind_now == block_kind::kDropper ? stat::gen::kInspectDropper
                                                                     : stat::gen::kInspectDispenser);
            };
            const std::vector<u8>& own = hopper                                   ? title_hopper_
                                         : crafter                                ? title_crafter_
                                         : block_kind_now == block_kind::kDropper ? title_dropper_
                                                                                  : title_dispenser_;
            nbt::Doc kept;
            base::ByteBuf named;
            const nbt::Tag name = kept_entry(chests_[id].keep, "CustomName", kept);
            const std::span<const u8> title = name ? nameless(name, named) : std::span<const u8>(own);
            if (watching && has_loot_table(id)) return cannot_watch(pi);
            if (!watching && !unlocks(chests_[id].keep, p.menu.inv.selected_item())) {
                chest_locked(pi, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5,
                             name ? text::Text::encoded(title)
                                  : text::Text::translatable(hopper                                   ? "container.hopper"
                                                             : crafter                                ? "container.crafter"
                                                             : block_kind_now == block_kind::kDropper ? "container.dropper"
                                                                                                      : "container.dispenser"));
                counted();
                return Used::kSuccess;
            }
            if (!unpack_loot(id, false, 0, pi, pi)) {
                wait_for_loot(pos, pi, hand, face);
                return Used::kSuccess;
            }
            if (p.menu.kind() != Menu::Kind::kInventory) close_menu(pi, true);
            p.open_counted = false;  // (no lid, nobody counts who looks)
            open_menu(pi, Menu::Kind::kChest,
                      hopper    ? gen::menu::kHopper
                      : crafter ? gen::menu::kCrafter3x3
                                : gen::menu::kGeneric3x3,
                      title, 1, hopper ? 5 : 9, crafter);
            p.open_pos = pos;
            p.open_data[0] = id;
            send_menu(pi);
            counted();
            return Used::kSuccess;
        }
        case block_kind::kShulkerBox:  // ShulkerBoxBlock.useWithoutItem: a ShulkerBoxMenu, where its lid has room to go up
        case block_kind::kBarrel: {    // BarrelBlock.useWithoutItem: a ChestMenu of three rows, whatever is on top of it
            if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
            const world::BlockEntityRef* be = world_.block_entity(pos.x, pos.y, pos.z);
            if (!be) return Used::kSuccess;
            if (be->data & kOpaqueBlockEntity) return Used::kSuccess;
            const u32 barrel = be->data;
            const bool shulker = block_kind_now == block_kind::kShulkerBox;
            // (A spectator's click is the game mode's, which asks the block for its menu and not whether it opens.)
            if (shulker && !watching && !shulker_can_open(state, pos, chests_[barrel])) return Used::kSuccess;
            nbt::Doc kept;
            base::ByteBuf named;
            const nbt::Tag name = kept_entry(chests_[barrel].keep, "CustomName", kept);
            const std::span<const u8> title =
                name ? nameless(name, named) : std::span<const u8>(shulker ? title_shulker_box_ : title_barrel_);
            if (watching && has_loot_table(barrel)) return cannot_watch(pi);
            if (!watching && !unlocks(chests_[barrel].keep, p.menu.inv.selected_item())) {
                chest_locked(pi, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5,
                             name ? text::Text::encoded(title)
                                  : text::Text::translatable(shulker ? "container.shulkerBox" : "container.barrel"));
                looked_into(shulker ? stat::gen::kOpenShulkerBox : stat::gen::kOpenBarrel);
                piglins::anger_nearby(*this, pi, true);
                return Used::kSuccess;
            }
            // RandomizableContainerBlockEntity.createMenu: unpackLootTable - and a barrel whose map is
            // still being looked for opens when it is found.
            if (!unpack_loot(barrel, false, 0, pi, pi)) {
                wait_for_loot(pos, pi, hand, face);
                return Used::kSuccess;
            }
            if (p.menu.kind() != Menu::Kind::kInventory) close_menu(pi, true);
            if (!watching) chest_opened(barrel, pi);  // Container.startOpen comes before the screen opens
            p.open_counted = true;
            // (ShulkerBoxMenu: a ChestMenu of three rows in all but its type and what its slots take - no shulker box.)
            open_menu(pi, Menu::Kind::kChest, shulker ? gen::menu::kShulkerBox : gen::menu::kGeneric9x3, title, 3, 0, false,
                      shulker);
            p.open_pos = pos;
            p.open_data[0] = barrel;
            send_menu(pi);
            looked_into(shulker ? stat::gen::kOpenShulkerBox : stat::gen::kOpenBarrel);
            // PiglinAi.angerNearbyPiglins(serverLevel, player, true), behind openMenu - whether it opened or was locked. (Once an
            // opening: a click that waited for what is in it is made again.)
            if (!watching) piglins::anger_nearby(*this, pi, true);
            return Used::kSuccess;
        }
        case block_kind::kChest: {  // ChestBlock.useWithoutItem -> getMenuProvider -> DoubleBlockCombiner
            if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
            const world::BlockEntityRef* be = world_.block_entity(pos.x, pos.y, pos.z);
            if (!be || chest_blocked(pos)) return Used::kSuccess;
            u32 first = be->data, second = kNone;
            const ChestState c = chest_state(state);
            // getOpenChestStat: ChestBlock's own, and TrappedChestBlock's.
            const stat::gen::Custom counted = world::block_info_of(state).block_entity == be_type::kTrappedChest
                                                  ? stat::gen::kTriggerTrappedChest
                                                  : stat::gen::kOpenChest;
            if (BlockPos other; chest_pair(state, pos, other)) {
                const world::BlockEntityRef* obe = block_entity_at(other);  // (`be` is not asked again)
                // (A half that is kept as the tag it came with keeps the pair shut.)
                if (chest_blocked(other) || (obe && (obe->data & kOpaqueBlockEntity))) return Used::kSuccess;
                // The right half is the first 27 slots (DoubleBlockCombiner.BlockType.FIRST).
                if (obe) second = obe->data;
                if (obe && c.type != kRight) std::swap(first, second);
            }
            // The name: its own - of a pair the first half's, else the second's (ChestBlock's
            // MenuProvider.getDisplayName) - or what a chest is called.
            nbt::Doc kept;
            base::ByteBuf named;
            nbt::Tag name = kept_entry(chests_[first].keep, "CustomName", kept);
            if (!name && second != kNone) name = kept_entry(chests_[second].keep, "CustomName", kept);
            const std::span<const u8> title = name              ? nameless(name, named)
                                              : second == kNone ? std::span<const u8>(title_chest_)
                                                                : std::span<const u8>(title_double_chest_);
            if (watching && (has_loot_table(first) || (second != kNone && has_loot_table(second)))) return cannot_watch(pi);
            // createMenu: both halves have to open (canOpen), or it rattles - from between them.
            if (!watching && (!unlocks(chests_[first].keep, p.menu.inv.selected_item()) ||
                              (second != kNone && !unlocks(chests_[second].keep, p.menu.inv.selected_item())))) {
                const Chest& a = chests_[first];
                const double dx = second == kNone ? 0.0 : (chests_[second].x - a.x) / 2.0,
                             dz = second == kNone ? 0.0 : (chests_[second].z - a.z) / 2.0;
                chest_locked(pi, a.x + 0.5 + dx, a.y + 0.5, a.z + 0.5 + dz,
                             name ? text::Text::encoded(title)
                                  : text::Text::translatable(second == kNone ? "container.chest" : "container.chestDouble"));
                looked_into(counted);
                piglins::anger_nearby(*this, pi, true);
                return Used::kSuccess;
            }
            // new ChestMenu: Container.startOpen comes before the screen opens.
            // "first.unpackLootTable(inventory.player); second.unpackLootTable(inventory.player)" - and a
            // chest whose map is still being looked for opens when it is found.
            {
                const bool first_filled = unpack_loot(first, false, 0, pi, pi);
                const bool second_filled = second == kNone || unpack_loot(second, false, 0, pi, pi);
                if (!first_filled) wait_for_loot({chests_[first].x, chests_[first].y, chests_[first].z}, pi, hand, face);
                if (!second_filled) wait_for_loot({chests_[second].x, chests_[second].y, chests_[second].z}, pi, hand, face);
                if (!first_filled || !second_filled) return Used::kSuccess;
            }
            if (p.menu.kind() != Menu::Kind::kInventory) close_menu(pi, true);
            if (!watching) {
                chest_opened(first, pi);
                if (second != kNone) chest_opened(second, pi);
            }
            p.open_counted = true;
            // ChestBlockEntity.createMenu: "level.getBlockEntity(worldPosition.below()) instanceof JukeboxBlockEntity" - of a chest
            // by itself, whatever a jukebox takes discs from.
            u32 below = kNone;
            if (second == kNone && world::block_info_of(state_for_client({pos.x, pos.y - 1, pos.z})).kind == block_kind::kJukebox)
                if (const world::BlockEntityRef* its = block_entity_at({pos.x, pos.y - 1, pos.z});
                    its && !(its->data & kOpaqueBlockEntity))
                    below = its->data;
            open_menu(pi, Menu::Kind::kChest,
                      below != kNone    ? gen::menu::kJukebox
                      : second == kNone ? gen::menu::kGeneric9x3
                                        : gen::menu::kGeneric9x6,
                      title, second == kNone ? 3 : 6);
            if (below != kNone) p.menu.over_jukebox(), p.open_jukebox = below;
            p.open_pos = pos;
            p.open_data[0] = first;
            p.open_data[1] = second;
            send_menu(pi);
            looked_into(counted);
            if (!watching) piglins::anger_nearby(*this, pi, true);  // (likewise)
            return Used::kSuccess;
        }
        // FenceBlock.useWithoutItem -> LeadItem.bindPlayerMobs: the mobs the player leads are tied
        // to the fence (server/entities/leashes.cpp). PASS when it leads none.
        case block_kind::kFence: return hand == 0 ? bind_led(pi, pos) : Used::kPass;
        case block_kind::kGate:
        case block_kind::kTrapdoor:
        case block_kind::kDoor: return use_openable(pi, pos, state, hand);
        case block_kind::kBed: return use_bed(pi, pos, state, hand);
        case block_kind::kSign:
        case block_kind::kWallSign:
        case block_kind::kHangingSign:
        case block_kind::kWallHangingSign: return use_sign(pi, pos, state, held, hand);
        default: return use_redstone(pi, pos, state, world::block_info_of(state), held, hand);  // server/redstone/switches.cpp
    }
}

// ---------------------------------------------------------------------------- names and locks

namespace {

// A text component that is kept as an entry of a tag, as a tag of its own (type, payload).
std::span<const u8> nameless(nbt::Tag entry, base::ByteBuf& scratch) {
    scratch.clear();
    *scratch.reserve(1) = entry.type;
    ++scratch.len;
    scratch.append(entry.bytes().data(), entry.bytes().size());
    return {scratch.data, scratch.len};
}

// ItemPredicate.test, of a lock: is `held` one of `items`, so many, and with these components exactly?
bool predicate_matches(nbt::Tag lock, const ItemStack& held) {
    if (const nbt::Tag items = lock.get("items")) {  // a HolderSet: "#tag", a name, or a list of names
        if (held.empty()) return false;
        const std::string_view own = world::item_name(held.item());
        bool found = false;
        if (items.type == nbt::kString && items.str().starts_with('#')) {
            std::vector<u16> members;
            cmd::tag_members("minecraft:item", items.str().substr(1), members);
            found = std::find(members.begin(), members.end(), held.item()) != members.end();
        } else if (items.type == nbt::kString) {
            found = items.str() == own;
        } else {
            for (const nbt::Tag e : items.elements()) found |= e.str() == own;
        }
        if (!found) return false;
    }
    if (const nbt::Tag count = lock.get("count")) {  // MinMaxBounds.Ints: one number, or {min, max}
        const i32 have = static_cast<i32>(held.count());
        if (count.type == nbt::kCompound) {
            const nbt::Tag min = count.get("min"), max = count.get("max");
            if ((min && have < min.as_int()) || (max && have > max.as_int())) return false;
        } else if (have != count.as_int()) {
            return false;
        }
    }
    if (const nbt::Tag components = lock.get("components")) {  // DataComponentExactPredicate: equal, each of them
        base::ByteBuf expected;
        for (const nbt::Tag e : components.entries()) {
            const std::string key = nbt::to_utf8(e.name());
            const u32 type = item::find_component(key);
            // (Whether it has the component at all comes first: the lock's is read for that alone, and may be long.)
            const item::Patches::Found has =
                held.empty() || type == item::kNoComponent ? item::Patches::Found{} : item::effective(held, type);
            if (has.state != item::Patches::State::kSet) return false;
            expected.clear();
            if (item::value_from_nbt(type, e, expected, true) != item::Verdict::kOk || has.value.size() != expected.len ||
                std::memcmp(has.value.data(), expected.data, expected.len) != 0)
                return false;
        }
    }
    return true;
}

}  // namespace

u32 Game::kept_of(const world::BlockEntityRef& ref, u32 kind) const {
    return ref.data & kOpaqueBlockEntity  ? ref.data & ~kOpaqueBlockEntity
           : chest_kind(kind)             ? chests_[ref.data].keep
           : kind == block_kind::kFurnace ? furnaces_[ref.data].keep
           : sign_kind(kind)              ? signs_[ref.data].keep
           : kind == block_kind::kConduit ? conduits_[ref.data].keep
           : gadget_kind(kind)            ? gadgets_[ref.data].keep
                                          : kNone;
}
u32 Game::kept_bytes(const world::BlockEntityRef& ref, u32 kind) const {
    const u32 keep = kept_of(ref, kind);
    return keep < opaque_.size() ? static_cast<u32>(opaque_[keep].size()) : 0;  // (kNone is beyond them all)
}

bool Game::unlocks(u32 keep, const ItemStack& held) const {
    nbt::Doc doc;
    const nbt::Tag lock = kept_entry(keep, "lock", doc);
    return !lock || predicate_matches(lock, held);
}

// BaseContainerBlockEntity.isLocked: "!lockKey.equals(LockCode.NO_LOCK)" - whatever it is that would open it. (One that asks
// nothing of what opens it is NO_LOCK.)
bool Game::has_lock(u32 keep) const {
    nbt::Doc doc;
    const nbt::Tag lock = keep == kNone ? nbt::Tag{} : kept_entry(keep, "lock", doc);
    return lock.type == nbt::kCompound && lock.size() != 0;
}

void Game::chest_locked(u32 pi, double x, double y, double z, const text::Text& name) {
    system_message(pi, text::Text::translatable("container.isLocked").arg(name), true);
    play_sound(gen::sound::kBlockChestLocked, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
}

// ---------------------------------------------------------------------------- a block item's components

// BlockItem.updateBlockStateFromTag, updateCustomBlockEntityTag and updateBlockEntityComponents
// can all be done here for this stack - or the block is not placed.
bool Game::can_apply_item_to_block(u32 block, const ItemStack& stack) {
    if (!stack.patch()) return true;
    const u32 kind = world::block_info(block).kind;
    const item::Patches::Found data = item::effective(stack, item::component::kBlockEntityData);
    if (data.state != item::Patches::State::kSet || (!chest_kind(kind) && kind != block_kind::kFurnace && !sign_kind(kind) &&
                                                     kind != block_kind::kConduit && !gadget_kind(kind)))
        return true;
    proto::Reader r(data.value);
    if (r.varint() != world::block_info(block).block_entity) return true;  // of another type: not looked at
    nbt::Doc doc;
    std::string why;
    return doc.parse({r.p, r.remaining()}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
           can_load_block_entity(block, doc.root(), why);
}

void Game::apply_item_to_block(BlockPos pos, const ItemStack& stack, u32 placer) {
    namespace comp = item::component;
    using State = item::Patches::State;
    // ---- updateBlockStateFromTag: BlockItemStateProperties.apply - the properties the block has, set to the values they have
    if (const item::Patches::Found properties = item::effective(stack, comp::kBlockState); properties.state == State::kSet) {
        const BlockState placed = world_.block(pos.x, pos.y, pos.z);
        const u32 block = world::block_of(placed), first = world::block_info(block).first_state;
        BlockState state = placed;
        proto::Reader r(properties.value);
        for (u32 n = r.varint(); n > 0 && r.ok; --n) {
            const std::string_view name = r.str(32767), value = r.str(32767);
            for (u32 i = 0, count = world::block_property_count(block); i < count; ++i) {
                const world::BlockProperty p = world::block_property(block, i);
                if (p.name != name) continue;
                const auto it = std::find(p.values.begin(), p.values.end(), value);
                if (it == p.values.end()) break;
                const i32 now = static_cast<i32>((state - first) / p.stride % p.values.size());
                state =
                    static_cast<BlockState>(state + (static_cast<i32>(it - p.values.begin()) - now) * static_cast<i32>(p.stride));
                break;
            }
        }
        if (state != placed) set_block(pos, state, kUpdateClients);
    }
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const u32 kind = world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind;
    const bool chest = chest_kind(kind);
    if (!chest && kind != block_kind::kFurnace && !sign_kind(kind) && kind != block_kind::kConduit && !gadget_kind(kind)) return;
    bool changed = false;
    std::string why;
    // ---- updateCustomBlockEntityTag: TypedEntityData.loadInto - what it saves, with the item's tag put over it
    // "if (type.onlyOpCanSetNbt() && (player == null || !player.canUseGameMasterBlocks())) return false":
    // BlockEntityTypes.OP_ONLY_CUSTOM_DATA - a sign's click runs a command, a spawner makes what its tag says. (No
    // player: a dispenser.)
    const bool op_only = sign_kind(kind) || kind == block_kind::kLectern || kind == block_kind::kCommandBlock ||
                         kind == block_kind::kSpawner || kind == block_kind::kTrialSpawner;
    const bool may_set = !op_only || (placer != kNone && game_master(placer));
    if (const item::Patches::Found data = item::effective(stack, comp::kBlockEntityData); data.state == State::kSet && may_set) {
        proto::Reader r(data.value);
        nbt::Doc over, now;
        base::ByteBuf saved, merged;
        if (r.varint() == ref->type &&
            over.parse({r.p, r.remaining()}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
            save_block_entity(pos.x, pos.y, pos.z, saved) == Saved::kOk &&
            now.parse({saved.data, saved.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) {
            *merged.reserve(1) = nbt::kCompound;
            ++merged.len;
            nbt::merge(now.root(), over.root(), merged);
            nbt::Doc all;
            if (all.parse({merged.data, merged.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
                load_block_entity(pos, all.root(), false, changed, why);
        }
    }
    ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (sign_kind(kind)) {
        // SignBlockEntity.applyImplicitComponents: its two texts and its wax are the stack's -
        // an empty text and no wax where the stack has none - and the rest are its components.
        Sign& sign = signs_[ref->data];
        const item::Patches::Found front = item::effective(stack, comp::kSignTextFront),
                                   back = item::effective(stack, comp::kSignTextBack);
        sign.text[0].assign(front.value.begin(), front.value.end());
        sign.text[1].assign(back.value.begin(), back.value.end());
        sign.waxed = item::effective(stack, comp::kWaxed).state == State::kSet;
        base::ByteBuf map, rest;
        nbt::Writer mw(map);
        u32 n = 0;
        if (stack.patch()) {
            for (const item::Patches::Entry& e : item::patches().entries(stack.patch())) {
                const bool taken = e.type == comp::kBlockEntityData || e.type == comp::kBlockState ||
                                   e.type == comp::kSignTextFront || e.type == comp::kSignTextBack || e.type == comp::kWaxed;
                if (e.removed || taken || item::transient(e.type)) continue;
                item::value_to_nbt(e.type, item::patches().wire(stack.patch()).subspan(e.off, e.len), mw,
                                   item::component_name(e.type));
                ++n;
            }
        }
        drop_kept(sign.keep);
        if (n) {
            mw.end_compound();
            nbt::Writer w(rest);
            w.root(nbt::kCompound);
            w.put_raw("components", nbt::kCompound, {map.data, map.len});
            w.end_compound();
            sign.keep = keep_tag({rest.data, rest.len});
        }
        sign_changed(ref->data);
        return;
    }
    // A head, a banner: what it is, is the stack's (server/blocks/heads.cpp).
    // ...and a copper golem's statue keeps what its stack has (a name), with nothing of its own.
    if (decor_kind(kind) || kind == block_kind::kGolemStatue) return decor_from_stack(pos, stack);
    if (kind == block_kind::kBeacon) return beacon_from_stack(pos, stack);                     // server/blocks/beacons.cpp
    if (kind == block_kind::kEnchantingTable) return enchanting_table_from_stack(pos, stack);  // server/blocks/enchanting.cpp
    if (kind == block_kind::kBeehive) return hive_from_stack(pos, stack);                      // server/blocks/hives.cpp
    if (kind == block_kind::kCommandBlock) return command_block_from_stack(pos, stack);        // server/blocks/command_blocks.cpp
    // A conduit and every other gadget - a comparator, a vault, a creaking heart - take nothing of the stack for themselves: no
    // applyImplicitComponents. So all its patch says is theirs to keep ("components = newPatch.split().added()"), and each is
    // given what it saves with that put into it, as from a tag: whatever else a kind keeps beside its components stays.
    if (kind == block_kind::kConduit || gadget_kind(kind)) {
        base::ByteBuf map, saved, all;
        nbt::Writer mw(map);
        u32 n = 0;
        if (stack.patch()) {
            for (const item::Patches::Entry& e : item::patches().entries(stack.patch())) {
                if (e.removed || e.type == comp::kBlockEntityData || e.type == comp::kBlockState || item::transient(e.type))
                    continue;
                item::value_to_nbt(e.type, item::patches().wire(stack.patch()).subspan(e.off, e.len), mw,
                                   item::component_name(e.type));
                ++n;
            }
        }
        if (n == 0) return;
        mw.end_compound();
        nbt::Doc now, told;
        if (save_block_entity(pos.x, pos.y, pos.z, saved) != Saved::kOk ||
            now.parse({saved.data, saved.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
            return;
        nbt::Writer w(all);
        w.root(nbt::kCompound);
        for (const nbt::Tag t : now.root().entries())
            if (t.name() != "components") w.put_raw(t.name(), t.type, t.bytes());
        w.put_raw("components", nbt::kCompound, {map.data, map.len});
        w.end_compound();
        if (told.parse({all.data, all.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            load_block_entity(pos, told.root(), true, changed, why);
        world_.mark_dirty(pos.x, pos.z);
        return;
    }
    // ---- updateBlockEntityComponents: BlockEntity.applyComponents. What the block entity takes
    // for itself (applyImplicitComponents): its name, its lock, what it holds...
    ItemStack* const items = chest ? chests_[ref->data].items : furnaces_[ref->data].items;
    // (A shelf is no BaseContainerBlockEntity: it takes the stacks alone - ShelfBlockEntity.applyImplicitComponents -
    // and a name or a lock on its stack is one of its components.)
    // (Nor is a decorated pot one: its stack - "ItemContainerContents.copyOne()" - and its sherds.)
    // (Nor are a chiseled bookshelf and a campfire: their stacks alone. A jukebox and an ender chest take nothing
    // of the stack - no applyImplicitComponents - and what a jukebox's stack says of a disc is its setPlacedBy's.)
    const bool pot = kind == block_kind::kDecoratedPot;
    const bool shelf = bare_container(kind) || pot;
    const bool takes_container = kind != block_kind::kJukebox && kind != block_kind::kEnderChest && kind != block_kind::kLectern;
    const u32 slots = chest ? container_size(kind) : Furnace::kSlots;
    u32& keep = chest ? chests_[ref->data].keep : furnaces_[ref->data].keep;
    if (kind == block_kind::kJukebox) jukebox_placed(pos);
    // ItemContainerContents.copyInto: every slot, from the item or empty
    for (u32 i = 0; takes_container && i < slots; ++i) items[i] = {};
    if (const item::Patches::Found held = item::effective(stack, comp::kContainer);
        takes_container && held.state == State::kSet) {
        std::vector<item::Contained> stacks;
        item::contained(comp::kContainer, held.value, stacks);
        for (const item::Contained& c : stacks)
            if (c.slot < slots) items[c.slot] = item::stack_of(c);
    }
    // ...and the rest of the stack's patch is the block entity's components: what was set, less
    // what it took (and block_entity_data, block_state).
    base::ByteBuf rest, value;
    nbt::Writer w(rest);
    w.root(nbt::kCompound);
    u32 entries = 0;
    nbt::Doc kept;
    if (const nbt::Tag used = kept_entry(keep, "RecipesUsed", kept)) {
        w.put_raw("RecipesUsed", used.type, used.bytes());
        ++entries;
    }
    // DecoratedPotBlockEntity.applyImplicitComponents: "components.getOrDefault(POT_DECORATIONS, EMPTY)" - the entry
    // `sherds` of its tag, which is left out of one that has none.
    if (const item::Patches::Found sherds = item::effective(stack, comp::kPotDecorations); pot && sherds.state == State::kSet) {
        // (PotDecorations.EMPTY on the wire: four sides that are not there, a byte each.)
        const bool none = sherds.value.size() == 4 && !(sherds.value[0] | sherds.value[1] | sherds.value[2] | sherds.value[3]);
        if (!none) {
            item::value_to_nbt(comp::kPotDecorations, sherds.value, w, "sherds");
            ++entries;
        }
    }
    if (const nbt::Tag align = kept_entry(keep, "align_items_to_bottom", kept)) {  // (a shelf's: no component says it)
        w.put_raw("align_items_to_bottom", align.type, align.bytes());
        ++entries;
    }
    // RandomizableContainerBlockEntity.applyImplicitComponents: the stack's CONTAINER_LOOT is the
    // table it is filled from - and without one, the table it had (of its tag) stays.
    if (const item::Patches::Found loot = item::effective(stack, comp::kContainerLoot);
        chest && !shelf && kind != block_kind::kBrewingStand && loot.state == State::kSet) {
        nbt::Doc named;  // SeededContainerLoot, a tag: loot_table, and seed if it is not 0
        if (named.parse(loot.value, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) {
            const nbt::Tag table = named.root().get("loot_table"), seed = named.root().get("seed");
            if (table.type == nbt::kString) {
                w.put_raw("LootTable", table.type, table.bytes());
                if (seed.numeric() && seed.as_long() != 0) w.put_long("LootTableSeed", seed.as_long());
                ++entries;
            }
        }
    } else if (chest) {
        nbt::Doc had;
        if (const nbt::Tag table = kept_entry(keep, "LootTable", had)) {
            w.put_raw("LootTable", table.type, table.bytes());
            if (const nbt::Tag seed = had.root().get("LootTableSeed")) w.put_raw("LootTableSeed", seed.type, seed.bytes());
            ++entries;
        }
    }
    if (const item::Patches::Found name = item::effective(stack, comp::kCustomName); !shelf && name.state == State::kSet) {
        w.put_raw("CustomName", static_cast<nbt::Type>(name.value[0]), name.value.subspan(1));
        ++entries;
    }
    if (const item::Patches::Found lock = item::effective(stack, comp::kLock); !shelf && lock.state == State::kSet) {
        w.put_raw("lock", static_cast<nbt::Type>(lock.value[0]), lock.value.subspan(1));
        ++entries;
    }
    if (stack.patch()) {
        base::ByteBuf map;
        nbt::Writer mw(map);
        u32 n = 0;
        for (const item::Patches::Entry& e : item::patches().entries(stack.patch())) {
            const bool taken =
                e.type == comp::kBlockEntityData || e.type == comp::kBlockState ||
                (takes_container && e.type == comp::kContainer) || (pot && e.type == comp::kPotDecorations) ||
                (!shelf && (e.type == comp::kCustomName || e.type == comp::kLock || (chest && e.type == comp::kContainerLoot)));
            if (e.removed || taken || item::transient(e.type)) continue;
            item::value_to_nbt(e.type, item::patches().wire(stack.patch()).subspan(e.off, e.len), mw,
                               item::component_name(e.type));
            ++n;
        }
        if (n) {
            mw.end_compound();
            w.put_raw("components", nbt::kCompound, {map.data, map.len});
            ++entries;
        }
    }
    w.end_compound();
    drop_kept(keep);
    if (entries) keep = keep_tag({rest.data, rest.len});
    world_.mark_dirty(pos.x, pos.z);
    // ("blockEntity.setChanged()": what it holds now is seen. A chiseled bookshelf's state says nothing of the books
    // its stack gave it - copyInto sets no state - until a slot is touched.)
    if (shelf) container_changed(pos);
}

Containers Game::containers(const Player& p) {
    Containers c;
    c.world = &menu_world_;
    if (p.menu.kind() == Menu::Kind::kChest && UNLIKELY(p.open_entity != 0)) {
        // (A boat's, a cart's: it is there for as long as the screen is - hold_gone.)
        c.chest[0] = holds_.find(ents_.slot[ents_.resolve(p.open_entity)])->items;
    } else if (p.menu.kind() == Menu::Kind::kChest && p.open_ender) {
        c.chest[0] = const_cast<ItemStack*>(p.ender);  // PlayerEnderChestContainer: the player's own
    } else if (p.menu.kind() == Menu::Kind::kChest) {
        c.chest[0] = chests_[p.open_data[0]].items;
        if (p.menu.crafter()) c.crafter = &chests_[p.open_data[0]];
        if (p.open_data[1] != kNone) c.chest[1] = chests_[p.open_data[1]].items;
        if (UNLIKELY(p.menu.jukebox())) {
            // (The jukebox may have gone from under the chest: its client is left with the last it was told, as vanilla's menu
            // holds on to a block entity that is no more.)
            const world::BlockEntityRef* its = world_.block_entity(p.open_pos.x, p.open_pos.y - 1, p.open_pos.z);
            if (its && its->data == p.open_jukebox && chests_[p.open_jukebox].ticker == Chest::kJukeboxTicker)
                c.numbers = chests_[p.open_jukebox].num + Chest::kPlaylist;
        }
    } else if (p.menu.kind() == Menu::Kind::kFurnace) {
        c.furnace = &furnaces_[p.open_data[0]];
    } else if (p.menu.kind() == Menu::Kind::kBrewing || p.menu.kind() == Menu::Kind::kLectern) {
        c.chest[0] = chests_[p.open_data[0]].items;
        c.numbers = chests_[p.open_data[0]].num;
    } else if (p.menu.kind() == Menu::Kind::kBeacon) {
        if (Beacon* b = beacon_of(p.open_data[0])) c.numbers = b->data;
    } else if (UNLIKELY(p.menu.kind() == Menu::Kind::kMount)) {
        mount_containers(p, c);
    } else if (UNLIKELY(p.menu.kind() == Menu::Kind::kMerchant)) {
        merchant_containers(p, c);
    }
    return c;
}

// ServerPlayer.openMenu: whatever was open closes, the client is told to open a screen, and the
// new menu becomes the player's. A menu with a container behind it sends its contents once the
// caller has said which (initMenu -> sendAllDataToRemote); the crafting menu, which has none,
// does it here.
void Game::open_menu(u32 pi, Menu::Kind kind, u32 menu_type, std::span<const u8> title, u32 rows, u32 slots, bool crafter,
                     bool shulker) {
    Player& p = players_[pi];
    if (p.menu.kind() != Menu::Kind::kInventory) close_menu(pi, true);
    p.container_counter = p.container_counter % 100 + 1;  // nextContainerCounter
    send(pi, cb::OpenScreen{p.container_counter, menu_type, title});
    p.menu.open(kind, p.container_counter, rows, slots, crafter, shulker);
    p.open_data[0] = p.open_data[1] = p.open_jukebox = kNone;
    p.open_ender = false;
    p.open_entity = 0;
    if (kind == Menu::Kind::kCrafting || kind == Menu::Kind::kAnvil || Menu::station(kind)) send_menu(pi);
    dirty_[pi] |= kMenuDirty;  // an open menu is looked at every tick (sync_menus)
}

// ServerPlayer.closeContainer (`tell_client`) / doCloseContainer: the open menu is removed -
// what it held for the player goes back to the inventory, a chest loses an opener - and the
// player's own menu is the open one again.
void Game::close_menu(u32 pi, bool tell_client) {
    Player& p = players_[pi];
    const Menu::Kind kind = p.menu.kind();
    if (tell_client) send(pi, cb::ContainerClose{p.menu.container_id()});
    const u32 chests[2] = {p.open_data[0], p.open_data[1]};
    p.menu.close(menu_ctx(pi));
    p.open_data[0] = p.open_data[1] = kNone;
    p.open_ender = false;
    const entity::Handle hold = std::exchange(p.open_entity, entity::Handle{0});
    apply_effects(pi);
    if (UNLIKELY(kind == Menu::Kind::kMerchant))
        merchant_menu_closed(hold, pi);  // (server/mobs/merchants.cpp)
    else if (UNLIKELY(hold != 0))
        hold_closed(hold, pi);
    if (kind == Menu::Kind::kChest && p.counted_down()) {  // ChestMenu.removed: container.stopOpen, each half for itself
        for (const u32 c : chests)
            if (c != kNone && chests_[c].alive) chest_closed(c, pi);
    }
    touch_inventory(pi);
}

// The stillValid of the open menu: its block is still there and within reach.
bool Game::menu_still_valid(u32 pi) {
    const Player& p = players_[pi];
    switch (p.menu.kind()) {
        case Menu::Kind::kChest:  // CompoundContainer.stillValid: both halves
            // ContainerEntity.isChestVehicleStillValid: "!isRemoved() && player.isWithinEntityInteractionRange(box, 4.0)"
            if (UNLIKELY(p.open_entity != 0)) return within_entity_reach(pi, ents_.resolve(p.open_entity), 4.0);
            for (const u32 c : p.open_data)
                if (c != kNone && !within_reach(pi, {chests_[c].x, chests_[c].y, chests_[c].z}, kMenuReach)) return false;
            return true;
        case Menu::Kind::kFurnace: return within_reach(pi, p.open_pos, kMenuReach);
        case Menu::Kind::kBrewing:  // Container.stillValidBlockEntity
            return chests_[p.open_data[0]].alive && within_reach(pi, p.open_pos, kMenuReach);
        case Menu::Kind::kEnchantment:  // "stillValid(access, player, Blocks.ENCHANTING_TABLE)"
            return world::block_info_of(world_.block(p.open_pos.x, p.open_pos.y, p.open_pos.z)).kind ==
                       block_kind::kEnchantingTable &&
                   within_reach(pi, p.open_pos, kMenuReach);
        case Menu::Kind::kBeacon:  // "stillValid(access, player, Blocks.BEACON)"
            return world::block_info_of(world_.block(p.open_pos.x, p.open_pos.y, p.open_pos.z)).kind == block_kind::kBeacon &&
                   within_reach(pi, p.open_pos, kMenuReach);
        case Menu::Kind::kMount: return mount_menu_valid(pi);  // (server/mobs/mob_horse.cpp)
        case Menu::Kind::kMerchant: return merchant_menu_valid(pi);
        case Menu::Kind::kLectern:  // LecternBlockEntity's bookAccess: ...and it holds a book
            return lectern_has_book(p.open_data[0]) && within_reach(pi, p.open_pos, kMenuReach);
        case Menu::Kind::kCrafting:
            return world::block_info_of(world_.block(p.open_pos.x, p.open_pos.y, p.open_pos.z)).kind ==
                       block_kind::kCraftingTable &&
                   within_reach(pi, p.open_pos, kMenuReach);
        case Menu::Kind::kAnvil:  // AnvilMenu.isValidBlock: #anvil
            return world::is(world_.block(p.open_pos.x, p.open_pos.y, p.open_pos.z), world::tag::block::kAnvil) &&
                   within_reach(pi, p.open_pos, kMenuReach);
        default:
            if (!Menu::station(p.menu.kind())) return true;
            return world::block_info_of(world_.block(p.open_pos.x, p.open_pos.y, p.open_pos.z)).kind ==
                       station_block_kind(p.menu.kind()) &&
                   within_reach(pi, p.open_pos, kMenuReach);
    }
}

// The block entity `data` (a chest or a furnace, by block kind) is gone: every menu on it says
// what changed one last time (ServerPlayer.tick: broadcastChanges) and closes.
void Game::close_menus_on(u32 kind, u32 data) {
    const Menu::Kind menu = kind == block_kind::kBrewingStand ? Menu::Kind::kBrewing
                            : kind == block_kind::kLectern    ? Menu::Kind::kLectern
                            : chest_kind(kind)                ? Menu::Kind::kChest
                                                              : Menu::Kind::kFurnace;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        Player& p = players_[pi];
        if (p.menu.kind() != menu || (p.open_data[0] != data && p.open_data[1] != data)) continue;
        tell_menu(pi);
        close_menu(pi, true);
    }
}

// ---------------------------------------------------------------------------- chests and barrels: who has one open

// ContainerOpenersCounter.onOpen / onClose, as the two block entities have them.
// ChestBlockEntity.playSound: its block's own sound (wood, copper, copper that has weathered),
// from the middle of the chest - of both halves, for a double one, whose left half stays silent.
// BarrelBlockEntity: its sound from the middle of the face that opens, and `open` on the block.
void Game::lid_moved(u32 chest, bool open, u32 by) {
    const BlockPos pos{chests_[chest].x, chests_[chest].y, chests_[chest].z};
    game_event(open ? events::kContainerOpen : events::kContainerClose, pos, by);  // (whatever is there now)
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    const world::BlockInfo& info = world::block_info_of(state);
    const float pitch = random_float() * 0.1f + 0.9f;
    if (info.kind == block_kind::kBarrel) {
        const u32 off = state - props::barrel::kFirst;
        const u32 facing = kBarrelFacing[off / props::barrel::kFacingStride];
        play_sound(open ? gen::sound::kBlockBarrelOpen : gen::sound::kBlockBarrelClose, cb::Sound::kSourceBlocks,
                   (pos.x + 0.5) + world::kStepX[facing] / 2.0, (pos.y + 0.5) + world::kStepY[facing] / 2.0,
                   (pos.z + 0.5) + world::kStepZ[facing] / 2.0, 0.5f, pitch);
        // updateBlockState: setBlockAndUpdate - the block entity stays, the neighbours hear of it.
        set_block(pos, static_cast<BlockState>(state - off % props::barrel::kFacingStride + (open ? 0 : 1)));
        return;
    }
    if (info.kind == block_kind::kEnderChest) {  // EnderChestBlockEntity's counter: its own two sounds, from its middle
        play_sound(open ? gen::sound::kBlockEnderChestOpen : gen::sound::kBlockEnderChestClose, cb::Sound::kSourceBlocks,
                   pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 0.5f, pitch);
        return;
    }
    if (info.kind != block_kind::kChest) return;  // (onOpen: the block is no chest any more)
    const ChestState s = chest_state(state);
    if (s.type == kLeft) return;
    double x = pos.x + 0.5, z = pos.z + 0.5;
    if (s.type == kRight) {
        const u32 dir = connected_direction(s);
        x += world::kStepX[dir] * 0.5;
        z += world::kStepZ[dir] * 0.5;
    }
    play_sound(info.alt[open ? 0 : 1], cb::Sound::kSourceBlocks, x, pos.y + 0.5, z, 0.5f, pitch);
}

// ContainerOpenersCounter.incrementOpeners: the first opener is heard and starts the recount;
// every one moves a chest's lid (ChestBlockEntity.signalOpenCount: a block event with the count -
// a barrel's openerCountChanged does nothing).
void Game::chest_opened(u32 chest, u32 by) {
    const BlockPos pos{chests_[chest].x, chests_[chest].y, chests_[chest].z};
    // (A shulker box counts for itself, and nothing recounts: ShulkerBoxBlockEntity.startOpen.)
    if (world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind == block_kind::kShulkerBox) return shulker_opened(chest, by);
    if (chests_[chest].open++ == 0) {
        lid_moved(chest, true, by);
        // ContainerOpenersCounter.scheduleRecheck: a tick of the block (one per chest at a time).
        schedule_tick(pos, world_.block(pos.x, pos.y, pos.z), kRecheckDelay);
    }
    if (is_chest(world_.block(pos.x, pos.y, pos.z)))
        block_event(pos.x, pos.y, pos.z, kEventOpenCount, static_cast<u8>(chests_[chest].open));
    trapped_chest_count_changed(pos);
}

// TrappedChestBlockEntity.signalOpenCount, when the count is another: what it powers - around it, and around the
// block under it - hears of it.
void Game::trapped_chest_count_changed(BlockPos pos) {
    const u32 block = world::block_of(world_.block(pos.x, pos.y, pos.z));
    if (LIKELY(block != world::block_of(gen::block::kTrappedChest))) return;
    update_neighbors_at(pos, block);
    update_neighbors_at({pos.x, pos.y - 1, pos.z}, block);
}

// ContainerOpenersCounter.decrementOpeners
void Game::chest_closed(u32 chest, u32 by) {
    const BlockPos pos{chests_[chest].x, chests_[chest].y, chests_[chest].z};
    if (world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind == block_kind::kShulkerBox) return shulker_closed(chest, by);
    const u32 before = chests_[chest].open;
    if (chests_[chest].open > 0 && --chests_[chest].open == 0) lid_moved(chest, false, by);
    if (is_chest(world_.block(pos.x, pos.y, pos.z)))
        block_event(pos.x, pos.y, pos.z, kEventOpenCount, static_cast<u8>(chests_[chest].open));
    if (before != chests_[chest].open) trapped_chest_count_changed(pos);
}

// ContainerOpenersCounter.getEntitiesWithContainerOpen, how many: the players whose menu is open on it - who watches is none of
// them ("!getLivingEntity().isSpectator()") - and the copper golems that stand at it (server/mobs/mob_copper_golem.cpp).
u32 Game::chest_users(BlockPos pos, u32 chest) {
    u32 n = 0;
    for (const Player& p : players_)
        n += p.menu.kind() == Menu::Kind::kChest && (p.open_data[0] == chest || p.open_data[1] == chest) && !p.spectator();
    return UNLIKELY(!chest_golems_.empty()) ? n + golems_at_chest(pos) : n;
}

// ChestBlock.tick / BarrelBlock.tick -> recheckOpen -> ContainerOpenersCounter.recheckOpeners:
// every five ticks an open chest counts again who has it open and says so - which is how someone
// who comes into view later sees its lid up, and how the lids of a double chest come down behind a
// copper golem.
void Game::recheck_chest(BlockPos pos) {
    const world::BlockEntityRef* be = world_.block_entity(pos.x, pos.y, pos.z);
    const bool barrel = be && be->type == be_type::kBarrel;
    if (!be ||
        (be->type != be_type::kChest && be->type != be_type::kTrappedChest && be->type != be_type::kEnderChest && !barrel) ||
        (be->data & kOpaqueBlockEntity))
        return;
    const u32 chest = be->data;
    const u32 open = chest_users(pos, chest);
    if (const u32 was = chests_[chest].open; open != was) {
        chests_[chest].open = static_cast<u16>(open);
        if (open != 0 && was == 0)
            lid_moved(chest, true, kNone);
        else if (open == 0)
            lid_moved(chest, false, kNone);
        trapped_chest_count_changed(pos);
    }
    if (!barrel) block_event(pos.x, pos.y, pos.z, kEventOpenCount, static_cast<u8>(open));
    if (open > 0) schedule_tick(pos, world_.block(pos.x, pos.y, pos.z), kRecheckDelay);
}

// Level.blockEvent: queued for this tick's runBlockEvents - once. Vanilla keeps its events in
// a set (an ObjectLinkedOpenHashSet of records), so one that is asked for twice before it is
// run is run once: a lid that falls in the tick of its chest's recount is told once.
void Game::block_event(i32 x, i32 y, i32 z, u8 b0, u8 b1, u32 of) {
    const u32 block = of != kNone ? of : world::block_of(world_.block(x, y, z));
    for (usize i = block_events_run_; i < block_events_.size(); ++i) {
        const BlockEventData& e = block_events_[i];
        if (e.x == x && e.y == y && e.z == z && e.b0 == b0 && e.b1 == b1 && e.block == block) return;
    }
    block_events_.push_back({x, y, z, b0, b1, block});
}

void Game::clear_block_events(const i32 lo[3], const i32 hi[3]) {
    const auto from = block_events_.begin() + static_cast<std::ptrdiff_t>(block_events_run_);
    block_events_.erase(std::remove_if(from, block_events_.end(),
                                       [&](const BlockEventData& e) {
                                           return e.x >= lo[0] && e.x <= hi[0] && e.y >= lo[1] && e.y <= hi[1] && e.z >= lo[2] &&
                                                  e.z <= hi[2];
                                       }),
                        block_events_.end());
}

// ServerLevel.runBlockEvents: each event, in the order it was asked for - one that an event asks for while it
// runs too (a piston that pushes a piston) - is answered by its block, if that is still the block it was asked
// of (doBlockEvent), and what the block says yes to goes to everyone within 64 blocks.
void Game::run_block_events() {
    if (LIKELY(block_events_.empty())) return;
    for (block_events_run_ = 0; block_events_run_ < block_events_.size();) {
        const BlockEventData e = block_events_[block_events_run_++];
        const BlockState state = world_.block(e.x, e.y, e.z);
        if (world::block_of(state) != e.block) continue;
        // (A chest's lid is its client's alone: ChestBlockEntity.triggerEvent says yes to its one event.)
        if (!is_chest(state) && !trigger_event(state, {e.x, e.y, e.z}, e.b0, e.b1)) continue;
        scratch_.clear();
        write_packet(scratch_, s_.compression_threshold, cb::BlockEvent{e.x, e.y, e.z, e.b0, e.b1, e.block});
        for (u32 i = 0; i < players_.size(); ++i) {
            const double dx = e.x - ents_.x[i], dy = e.y - ents_.y[i], dz = e.z - ents_.z[i];
            if (dx * dx + dy * dy + dz * dz < kBlockEventRange * kBlockEventRange) out(i).append(scratch_.data, scratch_.len);
        }
    }
    block_events_.clear();
    block_events_run_ = 0;
}

// ---------------------------------------------------------------------------- furnaces

// AbstractFurnaceBlockEntity.serverTick for every furnace, where vanilla ticks block entities:
// after the entities. One that neither burns nor could start costs one test.
void Game::tick_furnaces() {
    const u32 n = static_cast<u32>(furnaces_.size());
    for (u32 i = 0; i < n; ++i) {
        Furnace& f = furnaces_[i];
        if (LIKELY(f.idle()) || !f.alive) continue;
        // Level.shouldTickBlocksAt: block entities tick where chunks do.
        world::Chunk* chunk = world_.find(f.x >> 4, f.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking || !in_border({f.x, f.y, f.z}))) continue;
        chunk->dirty = true;  // BlockEntity.setChanged: what it holds is no longer what is on disk
        Furnace::Ticked t = f.tick({[](void* game, const Furnace& lit, i32& burns, float& speed) {
                                        item::Resolvable time, fast;
                                        if (!item::said_fuel(lit.items[Furnace::kFuel], time, fast)) return false;
                                        Game& g = *static_cast<Game*>(game);
                                        const BlockPos at{lit.x, lit.y, lit.z};
                                        const BlockState state = g.world_.block(at.x, at.y, at.z);
                                        burns = Tables::resolved(g, time, at, state, i32{0});
                                        speed = Tables::resolved(g, fast, at, state, 1.0f);
                                        return true;
                                    },
                                    this});
        const BlockPos pos{f.x, f.y, f.z};
        if (UNLIKELY(t.lit_changed)) {  // the block's `lit` follows: it glows, and the light with it
            const BlockState state = world_.block(pos.x, pos.y, pos.z);
            set_block(pos, static_cast<BlockState>(
                               state - (state - world::block_info_of(state).first_state) % props::furnace::kFacingStride +
                               (t.lit ? 0 : 1)));
        }
        if (UNLIKELY(!t.spilled.empty())) drop_contents(pos, &t.spilled, 1);  // Containers.dropItemStack
        if (UNLIKELY(t.changed)) container_changed(pos);                      // "if (changed) setChanged(level, pos, state)"
        if (UNLIKELY(t.cooked != 0)) furnace_used_recipe(furnaces_[i], t.cooked - 1u);
    }
}

// So much more that a player's packet has others told (Game::may_be_loud): within what it has?
bool Game::count_loud(Player& p, u32 weight) {
    p.loud -= static_cast<u32>(std::min<u64>(p.loud, (tick_ - p.loud_tick) * kLoudPerTick));
    p.loud_tick = tick_;
    if (p.loud >= kLoudBurst) return false;
    p.loud += weight;
    return true;
}

// ServerLevel.playSeededSound -> PlayerList.broadcast: everyone within the sound's range
// (SoundEvent.getRange: 16 blocks, more for a volume above 1).
void Game::play_sound(u32 sound, u32 source, double x, double y, double z, float volume, float pitch, u32 but) {
    if (UNLIKELY(sound == gen::kNoSound)) return;  // (an Optional<Holder<SoundEvent>> that is empty: a block's, an instrument's)
    sound_to(nullptr, static_cast<u32>(players_.size()), {sound, source, x, y, z, volume, pitch, 0}, but);
}

// ...one that a component of `whose` stack names (item::Sound): of the registry, or written out - which is as far to be heard as
// it says, where it says so, and whose name everybody is sent. A stack says what it likes, 64 sounds at the end of a bite, and a
// bite may end with every tick: so these are counted in a tick too, there against whose stack it is.
void Game::play_sound(const item::Sound& sound, u32 whose, u32 source, double x, double y, double z, float volume, float pitch,
                      u32 but) {
    const u32 n = static_cast<u32>(players_.size());
    if (LIKELY(sound.id != item::Sound::kNone)) {
        if (UNLIKELY(acting_ >= n && whose < n && !count_loud(players_[whose], 1))) return;
        return play_sound(sound.id, source, x, y, z, volume, pitch, but);  // (which counts it against whose packet this is)
    }
    if (!sound) return;
    const u32 payer = acting_ < n ? acting_ : whose, letters = static_cast<u32>(sound.name.size());
    if (payer < n && !count_loud(players_[payer], 1 + std::min(letters, entity::Tracker::kHeavyBytes) / kLoudBytes)) return;
    const double range = sound.fixed ? static_cast<double>(sound.range) : 16.0 * std::max(1.0, static_cast<double>(volume));
    if (UNLIKELY(letters > entity::Tracker::kHeavyBytes) &&
        !pay_long_name(payer < n ? ents_.slot[payer] : tracker_.purses().ground(chunk_of(x), chunk_of(z), true), letters, x, y, z,
                       range))
        return;
    tell_sound(nullptr, n, cb::SoundByName{sound.name, source, x, y, z, volume, pitch, 0, sound.fixed, sound.range}, range, but);
}

// The name of a sound may be 32767 letters, and what says it says it as often as it likes: a note block by a clock that needs
// nobody, a stack with every bite. A long one is paid for, for as many as hear it - or it is not heard. (Those of a resource pack
// are some thirty letters.)
bool Game::pay_long_name(u32 purse, usize letters, double x, double y, double z, double range) {
    u64 hearers = 0;
    for (usize i = 0; i < players_.size(); ++i) {
        const double dx = x - ents_.x[i], dy = y - ents_.y[i], dz = z - ents_.z[i];
        hearers += dx * dx + dy * dy + dz * dz < range * range;
    }
    return hearers != 0 &&
           tracker_.purses().pay(purse, entity::Purses::framing(letters) + entity::Purses::copies(letters, hearers));
}

// The same broadcast, by the list of who is near: whoever is within the range of such a volume is on it - not of a sound that
// has a range of its own (proto/sounds.hpp). The list holds
// for the moment it is asked in, so this may be called at any time of a loop - of a player's step as its packet is
// read, `but` that player, as of a mob's in the entities' tick.
void Game::play_sound_near(u32 sound, u32 source, double x, double y, double z, float volume, float pitch, u32 but) {
    if (UNLIKELY(sound == gen::kNoSound)) return;
    if (UNLIKELY(volume > kNearVolume || sound_reaches_as_it_says(sound)))
        return play_sound(sound, source, x, y, z, volume, pitch, but);
    const std::span<const u32> near = players_near(chunk_of(x), chunk_of(z)).players;
    sound_to(near.data(), static_cast<u32>(near.size()), {sound, source, x, y, z, volume, pitch, 0}, but);
}

// Of `n` players - `rows`, or with none given the first of them - whoever is within the sound's range hears it.
void Game::sound_to(const u32* rows, u32 n, const cb::Sound& sound, u32 but) {
    if (UNLIKELY(!may_be_loud())) return;
    tell_sound(rows, n, sound, sound_range(sound.sound, sound.volume), but);
}
// Written once, for the first who does: its seed is drawn then.
template <class Packet>
void Game::tell_sound(const u32* rows, u32 n, Packet sound, double range, u32 but) {
    bool written = false;
    for (u32 k = 0; k < n; ++k) {
        const u32 i = rows ? rows[k] : k;
        const double dx = sound.x - ents_.x[i], dy = sound.y - ents_.y[i], dz = sound.z - ents_.z[i];
        if (i == but || !(dx * dx + dy * dy + dz * dz < range * range)) continue;
        if (!written) {
            written = true;
            sound.seed = random();
            scratch_.clear();
            write_packet(scratch_, s_.compression_threshold, sound);
        }
        out(i).append(scratch_.data, scratch_.len);
    }
}

}  // namespace server
