// SPDX-License-Identifier: GPL-3.0-or-later
// Potent sulfur: dry in the air, wet under water - and, under water and over magma, a geyser that sleeps and erupts by
// turns; over lava, one that erupts without end. Its gas makes sick what breathes it over the water, an eruption
// throws up what is in its column.
//
// From the 26.3 jar, each function names the method it follows: PotentSulfurBlock (validBlockState,
// isSourceIfFluid, onPlace, triggerEvent, getTicker), PotentSulfurBlockEntity (the tickers SERVER_NAUSEA_EFFECT_TICKER,
// SERVER_WAITING_COUNTDOWN_TICKER and LAUNCH_ENTITY_TICKER, findNoxiousGasSourceBlock, isGeyserPassableBlock,
// getUnobstructedBlockCount, canBeReachedByNoxiousGas, geyserPositional).
//
// Which of the three tickers a block entity has is its state's (getTicker): a dry one none; a wet one the gas; a
// dormant one the countdown, then the gas; an erupting one the launch, then the countdown; one that erupts without
// end the launch. The countdown (`waitingCountdown`, the gadget's value - its `countdown` on disk) is drawn, every
// twentieth tick of the game, from a random source of the world's seed and the block's place (geyserPositional):
// the same geyser keeps the same rhythm, in vanilla's world as here.
//
// What is NOT here: the particles, the plume and the gas a client draws (its own tickers: animateTick,
// CLIENT_NOXIOUS_GAS_TICKER, CLIENT_GEYSER_PLUME_TICKER - and eruptionTick, which only they read); game events; a
// player in the column is thrown up by its own client (it simulates itself), and its fall distance is not reset
// here; the shapes that are a collision context's (scaffolding, powder snow) count as they are to nobody.
#include "server/game.hpp"
#include "world/collide.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace entity_type = proto::gen::entity_type;
namespace fx = proto::gen::effect;
namespace ps = proto::gen::props::potent_sulfur;

namespace {

enum : u32 { kDry, kWet, kDormant, kErupting, kContinuous };  // PotentSulfurState, as the states have it
constexpr i64 kGeyserSalt = -904011478;                       // GEYSER_SALT
constexpr i32 kMaxWater = 4;                                  // PotentSulfurBlock.ALLOWED_WATER_BLOCKS_ABOVE

u32 geyser_state(BlockState s) { return (s - world::block_info_of(s).first_state) / ps::kPotent_sulfur_stateStride; }
BlockState with_geyser_state(BlockState s, u32 v) {
    return static_cast<BlockState>(s - geyser_state(s) * ps::kPotent_sulfur_stateStride + v * ps::kPotent_sulfur_stateStride);
}
bool tagged(std::span<const unsigned short> tag, BlockState s) {
    const u32 block = world::block_of(s);
    for (const unsigned short b : tag)
        if (b == block) return true;
    return false;
}
u32 water_block() { return world::block_of(static_cast<BlockState>(gen::block::kWater)); }

// PotentSulfurBlockEntity.isGeyserPassableBlock: air, water, or what nothing collides with.
bool passable(BlockState s) {
    if (world::is_air(s) || world::block_of(s) == water_block()) return true;
    bool dynamic = false;
    return world::collision_boxes(s, dynamic).empty();
}

i32 floor_i(double v) {  // Mth.floor
    const i32 i = static_cast<i32>(v);
    return v < static_cast<double>(i) ? i - 1 : i;
}

}  // namespace

// PotentSulfurBlock.validBlockState: dry without a source of water over it; over lava that is a source (or no fluid)
// a geyser without end; over magma one that sleeps and erupts - and `starts` where it was none: its countdown is to
// be drawn anew (resetCountdown, potent_sulfur_update); anything else under the water: wet.
BlockState Game::potent_sulfur_state(BlockState state, BlockPos pos, bool& starts) const {
    starts = false;
    if (!world::holds_water_source(state_for_client({pos.x, pos.y + 1, pos.z}))) return with_geyser_state(state, kDry);
    const BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    const world::FluidState fluid = world::fluid_of(below);
    const bool source_if_fluid = fluid == 0 || world::fluid_source(fluid);  // isSourceIfFluid
    if (tagged(gen::geyser::kContinuous, below) && source_if_fluid) return with_geyser_state(state, kContinuous);
    if (tagged(gen::geyser::kPeriodic, below) && source_if_fluid) {
        const u32 now = geyser_state(state);
        starts = now != kErupting && now != kDormant;
        return now == kErupting ? state : with_geyser_state(state, kDormant);
    }
    return with_geyser_state(state, kWet);
}

// PotentSulfurBlock.updateShape: validBlockState of what it is.
BlockState Game::potent_sulfur_update(BlockState state, BlockPos pos) {
    bool starts = false;
    const BlockState now = potent_sulfur_state(state, pos, starts);
    if (const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
        starts && ref && !(ref->data & kOpaqueBlockEntity))
        gadgets_[ref->data].value = -1;
    return now;
}

// PotentSulfurBlock.onPlace: an eruption that starts - after a sleep, or one that is to have no end - is seen (a
// block event, which sets the eruption's first tick on the client) and heard.
void Game::potent_sulfur_placed(BlockState state, BlockPos pos) {
    const u32 now = geyser_state(state);
    if (now != kErupting && now != kContinuous) return;
    block_event(pos.x, pos.y, pos.z, 0, 0);
    play_sound(now == kContinuous ? gen::sound::kBlockPotentSulfurGeyserContinuousEruption
                                  : gen::sound::kBlockPotentSulfurGeyserEruption,
               cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
}

// PotentSulfurBlockEntity.findNoxiousGasSourceBlock: the first block over the water above it that the gas can be
// in - with four blocks of water at the most; none where something stands on the water, or there is more of it.
bool Game::geyser_gas_source(BlockPos origin, BlockPos& out) const {
    const i32 max_y = origin.y + kMaxWater + 1;
    for (BlockPos p{origin.x, origin.y + 1, origin.z}; p.y <= max_y; ++p.y) {
        const BlockState s = state_for_client(p);
        if (world::holds_water_source(s) && (world::block_of(s) == water_block() || passable(s))) continue;
        if (!world::is_air(s) && !passable(s)) return false;
        out = p;
        return true;
    }
    return false;
}

// The entities whose boxes meet `box` - every kind of them, players among them but for who watches - into
// `geyser_rows_` (Level.getEntitiesOfClass with EntitySelector.NO_SPECTATORS and ENTITY_STILL_ALIVE).
void Game::entities_touching(const world::Aabb& box, bool living_only) {
    geyser_rows_.clear();
    const u32 np = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < np; ++pi) {
        if (players_[pi].spectator() || (ents_.flags[pi] & entity::flag::kGone) || dead_or_dying(pi)) continue;
        const PoseSize size = pose_size(ents_.pose[pi]);
        if (world::intersects(world::entity_box(ents_.x[pi], ents_.y[pi], ents_.z[pi], size.width, size.height), box))
            geyser_rows_.push_back(pi);
    }
    const auto meets = [&](u32 row) {
        const entity_type::Info& info = entity_type::kInfo[ents_.type[row]];
        return world::intersects(world::entity_box(ents_.x[row], ents_.y[row], ents_.z[row], info.width, info.height), box);
    };
    if (push_grid_.size() > np) {
        const double wide = static_cast<double>(push_half_width_);
        push_grid_.for_each(push_cell_of(box.min[0] - wide), push_cell_of(box.min[2] - wide), push_cell_of(box.max[0] + wide),
                            push_cell_of(box.max[2] + wide), [&](u32 slot) {
                                const u32 row = ents_.by_slot(slot);
                                if (row >= np && meets(row) && !(living(row) && dead_or_dying(row))) geyser_rows_.push_back(row);
                            });
    }
    if (living_only) return;
    const auto add = [&](u32 slot) {
        const u32 row = ents_.by_slot(slot);
        if (row != kNone && meets(row)) geyser_rows_.push_back(row);
    };
    item_grid_.for_each(item_cell_of(box.min[0] - 0.125), item_cell_of(box.min[2] - 0.125), item_cell_of(box.max[0] + 0.125),
                        item_cell_of(box.max[2] + 0.125), add);
    if (orb_count_ != 0) {
        const double half = static_cast<double>(entity_type::kInfo[entity_type::kExperienceOrb].width / 2.0f);
        orb_grid_.for_each(item_cell_of(box.min[0] - half), item_cell_of(box.min[2] - half), item_cell_of(box.max[0] + half),
                           item_cell_of(box.max[2] + half), add);
    }
    for (const u32 slot : tnt_) add(slot);
    for (const u32 slot : falling_slots_) add(slot);
    for (const u32 slot : shot_slots_) add(slot);
}

// SERVER_NAUSEA_EFFECT_TICKER: every tenth tick of the game, what lives within two and a half blocks of the gas
// over the water - and breathes it: its eyes in what the gas can be in, three blocks from it at the most, over the
// water and in sight of it - is sick for four seconds.
void Game::geyser_gas(BlockPos source) {
    const world::Aabb area{{source.x - 2.5, static_cast<double>(source.y), source.z - 2.5},
                           {source.x + 3.5, source.y + 1.0, source.z + 3.5}};  // AABB(pos).inflate(2.5, 0, 2.5)
    entities_touching(area, true);
    const double cx = source.x + 0.5, cy = source.y + 0.5, cz = source.z + 0.5;
    for (const u32 row : geyser_rows_) {
        const bool player = row < players_.size();
        if (!player && !entity_type::kInfo[ents_.type[row]].living) continue;
        const double eye = ents_.y[row] + static_cast<double>(player ? pose_size(ents_.pose[row]).eyes
                                                                     : entity_type::kInfo[ents_.type[row]].eye_height);
        const double ex = ents_.x[row], ez = ents_.z[row];
        // canBeReachedByNoxiousGas
        if (!passable(state_for_client({floor_i(ex), floor_i(eye), floor_i(ez)}))) continue;
        const double dx = ex - cx, dy = eye - cy, dz = ez - cz;
        if (dx * dx + dy * dy + dz * dz > 9.0) continue;
        if (!world::holds_water_source(state_for_client({floor_i(ex), floor_i(eye - 1.0), floor_i(ez)}))) continue;
        const double from[3] = {cx, source.y - 1 + 0.5, cz}, to[3] = {ex, eye - 1.0, ez};
        if (world::clip_hits(world_, from, to)) continue;  // haveLineOfSight
        // "new MobEffectInstance(MobEffects.NAUSEA, 80, 0, true, true)"
        add_effect(row, {80, static_cast<u8>(fx::kNausea), 0,
                         static_cast<u8>(entity::Effect::kAmbient | entity::Effect::kVisible | entity::Effect::kShowIcon)});
    }
}

// SERVER_WAITING_COUNTDOWN_TICKER: every twentieth tick of the game, a countdown that ran out is drawn again - a
// sleep of ten ticks of it for every block of water over the first and fifteen to thirty besides, an eruption of a
// tick for every block of water over the first and one or two besides - and counted down; at its end the geyser
// erupts, or sleeps again.
void Game::geyser_countdown(Gadget& g, BlockState state, BlockPos pos, BlockPos source) {
    i32& countdown = g.value;
    if (countdown <= 0) {
        const i32 water = source.y - pos.y - 1;
        worldgen::XoroshiroRandom r =
            worldgen::XoroshiroRandom(info_.seed ^ kGeyserSalt).fork_positional().at(pos.x, pos.y, pos.z);
        if (geyser_state(state) == kDormant) {
            countdown = 10 * (water - 1) + r.next_int_between_inclusive(15, 30);
        } else {
            r.next_int();
            countdown = (water - 1) + r.next_int_between_inclusive(1, 2);
        }
    }
    if (countdown > 0) --countdown;
    if (countdown == 0) set_block(pos, with_geyser_state(state, geyser_state(state) == kDormant ? kErupting : kDormant));
}

// LAUNCH_ENTITY_TICKER: what is in the column over it - as high as six blocks for every block of water, while
// nothing stands in the way - and slower upwards than a third of a block a tick and a tenth for every block of
// water, is thrown up by a fifth of one. Not a player that flies, nor what rides, nor what the tag spares.
void Game::geyser_launch(BlockPos pos, BlockPos source) {
    const i32 water = source.y - pos.y - 1;
    // getUnobstructedBlockCount(level, pos.above(), water)
    const i32 force = 6 * water;
    i32 height = 0;
    while (height < force && passable(state_for_client({pos.x, pos.y + 1 + height, pos.z}))) ++height;
    // AABB(pos.above()).expandTowards(0, height - 1, 0)
    world::Aabb column{{static_cast<double>(pos.x), pos.y + 1.0, static_cast<double>(pos.z)},
                       {pos.x + 1.0, pos.y + 2.0, pos.z + 1.0}};
    if (height - 1 < 0)
        column.min[1] += height - 1;
    else
        column.max[1] += height - 1;
    entities_touching(column, false);
    const double slower_than = 0.30000001192092896 + static_cast<double>(water) * 0.1;
    const u32 np = static_cast<u32>(players_.size());
    for (const u32 row : geyser_rows_) {
        // (A player is thrown by its own client - which simulates it - and Player.canSimulateMovement is the server's
        // too, but what the server would add to its velocity is seen by nobody: see the top.)
        if (row < np) continue;
        if (entity_type::kInfo[ents_.type[row]].geyser_immune) continue;  // (and what rides: nothing rides here)
        const u32 slot = ents_.slot[row];
        // checkFallDistanceAccumulation: what goes no faster down than half a block a tick has fallen a block at most.
        if (slot < movers_.size() && ents_.vy[row] > -0.5 && movers_[slot].body.fall_distance > 1.0)
            movers_[slot].body.fall_distance = 1.0;
        if (ents_.vy[row] < slower_than) {  // addDeltaMovement(new Vec3(0, 0.2f, 0))
            wake(slot);
            ents_.vy[row] = ents_.vy[row] + static_cast<double>(0.2f);
        }
    }
}

// PotentSulfurBlockEntity's tickers, where vanilla ticks block entities: after the entities.
void Game::tick_geysers() {
    const u64 now = time_;
    for (usize i = 0; i < geysers_.size(); ++i) {
        const u32 id = geysers_[i];
        if (id == kNone) {
            geysers_[i] = geysers_.back();
            geysers_.pop_back();
            --i;
            continue;
        }
        Gadget& g = gadgets_[id];
        const BlockPos pos{g.x, g.y, g.z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking)) continue;  // Level.shouldTickBlocksAt
        const BlockState state = world_.block(pos.x, pos.y, pos.z);
        const u32 which = geyser_state(state);
        if (which == kDry) continue;
        BlockPos source;
        if (!geyser_gas_source(pos, source)) continue;  // (each ticker asks, and none does anything without it)
        switch (which) {
            case kWet:  // SERVER_NAUSEA_EFFECT_TICKER
                if (now % 10 == 0) geyser_gas(source);
                break;
            case kDormant:  // SERVER_WAITING_COUNTDOWN_TICKER.andThen(SERVER_NAUSEA_EFFECT_TICKER)
                if (now % 20 == 0) geyser_countdown(g, state, pos, source);
                if (now % 10 == 0 && geyser_gas_source(pos, source)) geyser_gas(source);
                break;
            case kErupting:  // LAUNCH_ENTITY_TICKER.andThen(SERVER_WAITING_COUNTDOWN_TICKER)
                geyser_launch(pos, source);
                if (now % 20 == 0 && geyser_gas_source(pos, source)) geyser_countdown(gadgets_[id], state, pos, source);
                break;
            default:  // kContinuous: LAUNCH_ENTITY_TICKER
                geyser_launch(pos, source);
                break;
        }
    }
}

}  // namespace server
