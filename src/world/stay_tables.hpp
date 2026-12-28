// SPDX-License-Identifier: GPL-3.0-or-later
// The tables by which a block can stay somewhere (world/stay.hpp) that a tag has a say in: as they lie now, or as they were when
// the server started, by which a world is generated for as long as it runs (world::start_tables).
#pragma once

#include "world/block.hpp"

namespace world {

struct StayTables {
    const u8* support = state::kSupportBytes;  // two bytes a state
    const u8* grow = state::kGrow;
    const u8* holds = state::kHolds;
    const u8* tree = state::kTree;
    const u8* connect = state::kConnect;
    const proto::gen::fire::Odds* fire = proto::gen::fire::kOdds;
    const u8* fluids = fluid::kFlags;
    const unsigned long long* block_sets = &tag::block::kSets[0][0];
    const unsigned long long* fluid_sets = &tag::fluid::kSets[0][0];

    ALWAYS_INLINE u32 supports(BlockState s) const { return support[2 * s] | static_cast<u32>(support[2 * s + 1]) << 8; }
    ALWAYS_INLINE bool is(BlockState s, tag::Block set) const {
        const u32 id = block_of(s);
        return block_sets[set.row * tag::block::kWords + (id >> 6)] >> (id & 63) & 1;
    }
    ALWAYS_INLINE bool fluid_is(BlockState s, tag::Fluid set) const {
        const u32 id = fluid::kType[state::kFluid[s]];
        return fluid_sets[set.row * tag::fluid::kWords + (id >> 6)] >> (id & 63) & 1;
    }
    // FluidState.isSourceOfType(tag)
    ALWAYS_INLINE bool fluid_source_is(BlockState s, tag::Fluid set) const {
        return fluid_source(state::kFluid[s]) && fluid_is(s, set);
    }
    ALWAYS_INLINE bool in_water(BlockState s) const { return fluids[state::kFluid[s]] & fluid::kInWater; }
    ALWAYS_INLINE bool in_lava(BlockState s) const { return fluids[state::kFluid[s]] & fluid::kInLava; }
};

}  // namespace world
