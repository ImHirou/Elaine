// SPDX-License-Identifier: GPL-3.0-or-later
// Bone meal on the blocks whose kind does not say what it does to them: BoneMealItem.growCrop for the classes
// of gen_game.MEALS (proto::gen::meal). The crops and the stems are server/blocks/crops.cpp, what grows by itself
// server/blocks/growers.cpp, saplings and leaves server/blocks/trees.cpp - where the features are placed, too.
//
// From the 26.3 jar, each case names its class: GrassBlock, NyliumBlock, BonemealableFeaturePlacerBlock (moss),
// AzaleaBlock, MushroomBlock, NetherFungusBlock, NetherrackBlock, RootedDirtBlock, TallGrassBlock,
// ShortDryGrassBlock, TallDryGrassBlock, BushBlock, FireflyBushBlock, FlowerBedBlock, TallFlowerBlock, and
// BonemealableBlock.findSpreadableNeighbourPos.
//
// What is NOT here: seagrass, the sea pickle and BoneMealItem.growWaterPlant are server/blocks/water_plants.cpp, the
// dripleaves server/blocks/dripleaf.cpp.
#include "server/game.hpp"

#include PROTO_GEN_WORLDGEN_FEATURES_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace meal = proto::gen::meal;
namespace st = world::state;
namespace ft = proto::gen::worldgen::feature;

// False where the block is no target now (isValidBonemealTarget); a target takes the bone meal whether it
// helped or not (isBonemealSuccess).
bool Game::meal_other(BlockState state, const BlockInfo& info, BlockPos pos) {
    const meal::Row* row = nullptr;
    for (const meal::Row& r : meal::kRows)
        if (r.first_state == info.first_state) row = &r;
    if (!row) return false;
    const BlockPos above{pos.x, pos.y + 1, pos.z}, below{pos.x, pos.y - 1, pos.z};
    const auto inside = [&](i32 y) { return y >= world_.min_y() && y <= world_.max_y(); };  // isInsideBuildHeight
    const auto empty = [&](BlockPos p) { return world::is_air(state_for_client(p)); };
    const BlockState to = static_cast<BlockState>(row->to);
    static constexpr u8 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};
    // BonemealableBlock.getSpreadableNeighbourPos: the first of the four sides, in `order`, that is empty and
    // where `to` can stand.
    const auto spread_to = [&](const u8* order, BlockPos& out) {
        for (u32 i = 0; i < 4; ++i) {
            const BlockPos p{pos.x + world::kStepX[order[i]], pos.y, pos.z + world::kStepZ[order[i]]};
            if (empty(p) && can_survive(to, p)) {
                out = p;
                return true;
            }
        }
        return false;
    };
    switch (row->how) {
        case meal::kGrass:
            if (!empty(above) || !inside(above.y)) return false;
            meal_grass(state, pos);
            return true;
        case meal::kNylium:
            if (!empty(above) || !inside(above.y)) return false;
            meal_nylium(above);
            return true;
        case meal::kPlacer:  // BonemealableFeaturePlacerBlock: its feature on it
            if (!empty(above)) return false;
            if (const i32 feature = feature_of(info); feature >= 0) grow_feature(static_cast<u32>(feature), above);
            return true;
        case meal::kAzalea: return meal_azalea(state, pos);
        case meal::kHangingMoss: return meal_hanging_moss(state, info, pos);  // server/blocks/attached.cpp
        case meal::kMossyCarpet: return meal_mossy_carpet(state, info, pos);
        case meal::kLichen: return meal_lichen(state, info, pos);
        case meal::kShelfMushroom:  // ShelfMushroomBlock: the larger of its two, and nothing for one that is
            if ((state - info.first_state) / gen::props::shelf_mushroom::kAgeStride >= 1) return false;
            set_block(pos, static_cast<BlockState>(state + gen::props::shelf_mushroom::kAgeStride), kUpdateClients);
            return true;
        case meal::kMushroom: {
            // MushroomBlock: with room for the cap, four times in ten the huge one - the mushroom gone first,
            // and back if none came (growMushroom).
            const i32 feature = feature_of(info);
            if (feature < 0) return false;
            // "feature instanceof AbstractHugeMushroomFeature mushroomFeature", and room for "4 +
            // mushroomFeature.foliageRadius()".
            const ft::Feature& huge = ft::kFeatures[feature];
            if (huge.type != ft::FeatureType::kHugeBrownMushroom && huge.type != ft::FeatureType::kHugeRedMushroom) return false;
            const i64 room = 4 + i64{ft::kMushrooms[huge.a].foliage_radius};
            if (room > 4096 || !inside(pos.y + static_cast<i32>(room))) return false;
            if (!(static_cast<double>(random_float()) < 0.4)) return true;
            remove_block(pos);
            if (!grow_feature(static_cast<u32>(feature), pos)) set_block(pos, state);
            return true;
        }
        case meal::kFungus: {  // NetherFungusBlock: on its own nylium, four times in ten the huge one
            const i32 feature = feature_of(info);
            if (world::block_of(state_for_client(below)) != world::block_of(to) || !inside(above.y)) return false;
            if (static_cast<double>(random_float()) < 0.4 && feature >= 0) grow_feature(static_cast<u32>(feature), pos);
            return true;
        }
        case meal::kNetherrack: {
            // NetherrackBlock: under what lets the sky through, it is the nylium that is beside it - of two, either.
            if (!(st::kTree[state_for_client(above)] & st::kLetsSkyDown)) return false;
            bool warped = false, crimson = false, any = false;  // (#nylium, of which two are known by name)
            for (i32 dy = -1; dy <= 1; ++dy)
                for (i32 dz = -1; dz <= 1; ++dz)
                    for (i32 dx = -1; dx <= 1; ++dx) {
                        const BlockState beside = state_for_client({pos.x + dx, pos.y + dy, pos.z + dz});
                        if (!world::is(beside, world::tag::block::kNylium)) continue;
                        const u32 block = world::block_of(beside);
                        any = true;
                        warped |= block == world::block_of(static_cast<BlockState>(gen::block::kWarpedNylium));
                        crimson |= block == world::block_of(static_cast<BlockState>(gen::block::kCrimsonNylium));
                    }
            if (!warped && !crimson) return any;
            if (warped && crimson) warped = (random() >> 63) != 0;  // nextBoolean
            set_block(pos, static_cast<BlockState>(warped ? gen::block::kWarpedNylium : gen::block::kCrimsonNylium));
            return true;
        }
        case meal::kRootedDirt:  // RootedDirtBlock: roots hang under it
            if (!empty(below) || !inside(below.y)) return false;
            set_block(below, to);
            return true;
        case meal::kTallGrass: {
            // TallGrassBlock: the plant of two blocks it grows into, where that could stand and has room
            // (DoublePlantBlock.placeAt(level, grown, pos, 2)).
            const BlockInfo& grown = world::block_info_of(to);
            if (!(st::kSupport[state_for_client(below)] & grown.alt[0]) || !empty(above) || !inside(above.y)) return false;
            set_block(pos, to, kUpdateClients);
            set_block(above, static_cast<BlockState>(to - gen::props::double_plant::kHalfStride), kUpdateClients);
            return true;
        }
        case meal::kShortDryGrass:  // ShortDryGrassBlock: tall dry grass
            set_block(pos, to);
            return true;
        case meal::kTallDryGrass:  // TallDryGrassBlock: short dry grass beside it
        case meal::kBush: {        // BushBlock, FireflyBushBlock: another beside it
            BlockPos at;
            if (!spread_to(kHorizontal, at)) return false;
            u8 order[4] = {kHorizontal[0], kHorizontal[1], kHorizontal[2], kHorizontal[3]};
            for (u32 i = 4; i > 1; --i) std::swap(order[i - 1], order[random_int(i)]);  // Direction.Plane.shuffledCopy
            spread_to(order, at);
            set_block(at, to);
            return true;
        }
        case meal::kFlowerBed:  // FlowerBedBlock: one more in the block (`flower_amount`, its last property) - or one dropped
            if ((state - info.first_state) % gen::props::flower_bed::kFacingStride < 3)
                set_block(pos, static_cast<BlockState>(state + 1), kUpdateClients);
            else
                pop_resource(pos, ItemStack(info.item, 1));
            return true;
        case meal::kTallFlower:  // TallFlowerBlock: one of itself
            pop_resource(pos, ItemStack(info.item, 1));
            return true;
        case meal::kSeagrass: return meal_seagrass(pos, to);  // server/blocks/water_plants.cpp
        case meal::kSeaPickle: return meal_sea_pickle(state, info, pos);
        case meal::kSmallDripleaf:
        case meal::kBigDripleaf:
        case meal::kBigDripleafStem: return meal_dripleaf(row->how, state, info, pos);  // server/blocks/dripleaf.cpp
        default: return false;
    }
}

}  // namespace server
