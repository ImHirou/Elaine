// SPDX-License-Identifier: GPL-3.0-or-later
// BlockStateProvider and BlockPredicate (net.minecraft.world.level.levelgen.feature.stateproviders and .blockpredicates, 26.3) as
// a file has them: which block stands at a place, and what is asked of the places about it. Read by their codecs, and asked in a
// level that is there - what an item makes of a block it is used on (BlockTransformer).
//
// World generation has the jar's as rows, by its own region (worldgen/feature.cpp).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "base/types.hpp"
#include "proto/wire.hpp"
#include "server/packs/int_provider.hpp"
#include "world/block.hpp"
#include "worldgen/noise.hpp"

namespace server::packs {

// Heightmap.Types, as world::heightmap has them
inline constexpr std::string_view kHeightmapNames[] = {"WORLD_SURFACE_WG", "WORLD_SURFACE",   "OCEAN_FLOOR_WG",
                                                       "OCEAN_FLOOR",      "MOTION_BLOCKING", "MOTION_BLOCKING_NO_LEAVES"};

// What is asked of the level (LevelAccessor): the game's is in server/items/transformers.cpp, a test's its own.
struct StateLevel {
    StateLevel() = default;
    StateLevel(const StateLevel&) = delete;
    StateLevel& operator=(const StateLevel&) = delete;
    virtual ~StateLevel() = default;
    virtual world::BlockState state(proto::BlockPos) = 0;
    virtual bool survives(world::BlockState, proto::BlockPos) = 0;  // BlockState.canSurvive
    virtual bool sturdy(proto::BlockPos, u32 /*dir*/) = 0;          // isFaceSturdy, of what stands there
    virtual u32 biome(proto::BlockPos) = 0;
    virtual i32 surface(u32 heightmap, i32 x, i32 z) = 0;  // getHeight, by the numbers of world::heightmap
    virtual bool unobstructed(proto::BlockPos) = 0;        // isUnobstructed(null, Shapes.block().move(pos)): nobody is in the way
    i32 min_y = 0, height = 0;                             // the level's own (LevelHeightAccessor): what lies in the world
    // VerticalAnchor.Context.from(level): what of that its generator fills, by which a VerticalAnchor goes. (The nether is 256
    // high, and 128 of it are made.)
    i32 gen_min_y = 0, gen_height = 0, sea_level = 0;
    // What may be asked yet, in units of some fifty nanoseconds: each predicate and each provider that is come to is one, and
    // pays for what it goes through besides - who answers a question above that costs more than a look at a block pays for it
    // there. (A box of predicates holds 35 937 places, and a predicate that is another such box asks each of those of each.)
    i64 left = 0;
    // Nothing is made of it: what may be asked is spent, or vanilla ends in an exception here. Once it is so it stays so.
    bool over = false;
    bool pay(i64 n = 1) {
        if (over) return false;
        if (left < n) return left = 0, over = true, false;
        return left -= n, true;
    }
    i32 throws() { return over = true, -1; }
};

struct BlockPredicate {
    enum Kind : u8 {
        kMatchingBlocks,
        kMatchingBlockTag,
        kMatchingFluids,
        kMatchingBiomes,
        kHasSturdyFace,
        kSolid,
        kReplaceable,
        kWouldSurvive,
        kInsideWorldBounds,
        kAnyOf,
        kAllOf,
        kNot,
        kTrue,
        kUnobstructed,
        kHeightRange,
        kVolumeMatch,
        kBelowHeightmap,
    };
    struct Anchor {  // VerticalAnchor
        enum From : u8 { kAbsolute, kAboveBottom, kBelowTop, kSeaLevel } from = kAbsolute;
        i32 at = 0;
        i32 y(const StateLevel& level) const;  // resolveY
    };
    Kind kind = kTrue;
    u8 direction = 0;           // kBelowHeightmap: which one
    i32 offset[3] = {0, 0, 0};  // kVolumeMatch: `min`
    i32 most[3] = {0, 0, 0};    // ...and `max`
    Anchor low, high;
    world::BlockState state = world::kAir;
    u64 fluid_states = ~0ull;  // kMatchingFluids: `state`, a bit for each FluidState it holds for
    NamedSet set;
    std::vector<BlockPredicate> terms;

    bool test(StateLevel& level, proto::BlockPos pos) const;
    // MatchingFluidsPredicate.test, of the fluid of the block
    bool has_fluid(world::FluidState f) const { return set.has(world::fluid_type(f)) && (fluid_states >> f & 1) != 0; }
    bool with(const proto::Tags& tags, Allowance* may);  // (as StateProvider::with)
};

struct StateProvider {
    enum Kind : u8 {
        kCopyProperties,
        kDualNoise,
        kNoise,
        kNoiseThreshold,
        kRandomBlock,
        kRandomizedInt,
        kRotated,
        kRuleBased,
        kSimple,
        kWeighted,
    };
    Kind kind = kSimple;
    world::BlockState state = world::kAir;        // kSimple; kNoiseThreshold: default_state
    std::vector<world::BlockState> states, high;  // kNoise, kDualNoise, kWeighted; kNoiseThreshold: low_states, high_states
    std::vector<i32> weights;                     // kWeighted (summed)
    std::vector<StateProvider>
        terms;  // what another is made of: one; kRuleBased: what each rule gives, and `fallback` behind them
    std::vector<BlockPredicate> rules;  // kRuleBased: if_true
    NamedSet blocks;                    // kRandomBlock
    std::string property;               // kRandomizedInt
    IntProvider values;                 // ...
    i32 direction = -1;                 // kRotated; less than nought: any
    std::shared_ptr<const std::vector<worldgen::Layer>> noise, slow;
    float scale = 1.0f, slow_scale = 1.0f, threshold = 0.0f, high_chance = 0.0f;
    i32 variety[2] = {1, 1};

    // getOptionalState: less than nought where it has none - or it is over (StateLevel::over).
    i32 optional_state(StateLevel& level, const Draws& draws, proto::BlockPos pos) const {
        const i32 its = state_at(level, draws, pos);
        return level.over ? -1 : its;
    }

    // Every set of a tag's in it as these tags have it. False: none is another.
    bool with(const proto::Tags& tags, Allowance* may);

  private:
    i32 state_at(StateLevel& level, const Draws& draws, proto::BlockPos pos) const;
};

// BlockStateProvider.CODEC: a state, one that is written out, or the name of one of the registry worldgen/block_state_provider,
// whose file is read then. BlockPredicate.CODEC. False: `in` says what is wrong.
bool read_state_provider(const Reading& r, Record& in, std::string_view key, std::string& why, StateProvider& out);
// BlockStateProvider.DIRECT_CODEC, of what stands somewhere: a state or a provider, and no name.
bool read_written_state_provider(const Reading& r, const Record::Both& at, std::string& why, StateProvider& out);
// VerticalAnchor.CODEC, of what stands somewhere. False: it is none.
bool read_anchor(const Reading& r, const Record::Both& at, BlockPredicate::Anchor& out);
bool read_block_predicate(const Reading& r, Record& in, std::string_view key, std::string& why, BlockPredicate& out);

}  // namespace server::packs
