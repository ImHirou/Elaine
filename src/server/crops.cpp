// SPDX-License-Identifier: GPL-3.0-or-later
// Farmland, and what grows on it: wheat, carrots, potatoes, beetroots, the torchflower's crop - and
// the stems of pumpkins and melons, which put their fruit beside them (StemBlock.randomTick).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   FarmlandBlock (canSurvive, randomTick, isNearWater, shouldMaintainFarmland, turnToBaseBlock, fallOn)
//   Block.pushEntitiesUp
//   CropBlock (randomTick, getGrowthSpeed, canSurvive, hasSufficientLight, getStateForAge),
//   BeetrootBlock and TorchflowerCropBlock (randomTick)
//
// What a state is to them is a bit of it (state::kGrow: the tags #grows_crops and
// #maintains_farmland, #supports_crops), and what a crop grows to is its
// block's (BlockInfo::alt). A crop asks for light without what the night takes of the sky
// (getRawBrightness(pos, 0)): it grows by night under an open sky.
//
// What is NOT here:
//   * rain (FarmlandBlock.randomTick: Level.isRainingAt wets it too) - it rains on no block yet;
//   * the game rule mob_griefing and spawn protection: whatever is large enough tramples;
//   * a ravager in a crop (CropBlock.entityInside): no mob walks;
//   * game events.
#include "server/game.hpp"

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace st = world::state;

// FarmlandBlock.canSurvive: nothing solid on it - or what keeps farmland (a crop, a stem, a fence gate).
bool Game::farmland_survives(BlockPos pos) const {
    const BlockState above = state_for_client({pos.x, pos.y + 1, pos.z});
    return !world::is_solid(above) || (st::kGrow[above] & st::kMaintainsFarmland);
}

// FarmlandBlock.isNearWater: water - a block of it, or in a block - within four blocks, level with
// the farmland or one above.
bool Game::near_water(BlockPos pos) const {
    for (i32 y = pos.y; y <= pos.y + 1; ++y)
        for (i32 z = pos.z - 4; z <= pos.z + 4; ++z)
            for (i32 x = pos.x - 4; x <= pos.x + 4; ++x)
                if (world::holds_water(state_for_client({x, y, z}))) return true;
    return false;
}

// FarmlandBlock.randomTick: wet through near water, a step drier without, and dirt again when it
// has dried out with nothing on it that keeps it.
void Game::tick_farmland(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    const u32 moisture = state - info.first_state;
    if (near_water(pos)) {
        if (moisture < 7) set_block(pos, static_cast<BlockState>(info.first_state + 7), kUpdateClients);
    } else if (moisture > 0) {
        set_block(pos, static_cast<BlockState>(state - 1), kUpdateClients);
    } else if (!(st::kGrow[state_for_client({pos.x, pos.y + 1, pos.z})] & st::kMaintainsFarmland)) {
        turn_to_base_block(state, pos);
    }
}

// FarmlandBlock.turnToBaseBlock: Block.pushEntitiesUp - whatever stands in the sixteenth of a block
// that dirt has more than farmland is put on top of it - then the dirt.
void Game::turn_to_base_block(BlockState state, BlockPos pos) {
    const world::Aabb gained{
        {static_cast<double>(pos.x), static_cast<double>(pos.y) + 0.9375, static_cast<double>(pos.z)},
        {static_cast<double>(pos.x) + 1.0, static_cast<double>(pos.y) + 1.0, static_cast<double>(pos.z) + 1.0}};
    item_scratch_.clear();
    const auto meets = [&](u32 row, float width, float height) {
        if (world::intersects(gained, world::entity_box(ents_.x[row], ents_.y[row], ents_.z[row], width, height)))
            item_scratch_.push_back(ents_.slot[row]);
    };
    const u32 np = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < np; ++pi)
        if (!players_[pi].spectator()) meets(pi, pose_size(ents_.pose[pi]).width, pose_size(ents_.pose[pi]).height);
    const auto others = [&](u32 slot) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone || row < np) return;
        const entity_type::Info& type = entity_type::kInfo[ents_.type[row]];
        meets(row, type.width, type.height);
    };
    const i32 x0 = pos.x - 2, z0 = pos.z - 2, x1 = pos.x + 3, z1 = pos.z + 3;  // (no box here is wider than four blocks)
    push_grid_.for_each(push_cell_of(x0), push_cell_of(z0), push_cell_of(x1), push_cell_of(z1), others);
    item_grid_.for_each(item_cell_of(x0), item_cell_of(z0), item_cell_of(x1), item_cell_of(z1), others);
    for (const u32 slot : item_scratch_) {
        const u32 row = ents_.by_slot(slot);
        // "teleportRelative(0, 1 + Shapes.collide(Y, box.move(0, 1, 0), [gained], -1), 0)": a block up, and
        // down again onto the dirt - for what has its feet in the block; anything else comes down as far.
        const double feet = ents_.y[row], top = static_cast<double>(pos.y) + 1.0;
        const double down = feet + 1.0 >= top ? std::max(-1.0, -((feet + 1.0) - top)) : -1.0;
        const double up = 1.0 + (std::abs(down) < 1.0e-7 ? 0.0 : down);
        if (up != 0.0) teleport(row, ents_.x[row], feet + up, ents_.z[row], kRelAll, ents_.yaw[row], ents_.pitch[row], false);
    }
    set_block(pos, world::block_info_of(state).alt[0]);
}

// FarmlandBlock.fallOn, before Block's: the further the fall the likelier, what lives and is
// large enough - a player, a cow; not a chicken - tramples the farmland it comes down on.
void Game::trample(u32 row, BlockPos pos, double distance) {
    if (!(static_cast<double>(random_float()) < distance - 0.5)) return;
    const BlockState state = state_for_client(pos);
    if (world::block_info_of(state).kind != block_kind::kFarmland) return;
    const bool player = row < players_.size();
    const entity_type::Info& type = entity_type::kInfo[ents_.type[row]];
    const float width = player ? pose_size(ents_.pose[row]).width : type.width;
    const float height = player ? pose_size(ents_.pose[row]).height : type.height;
    if (width * width * height > 0.512f) turn_to_base_block(state, pos);
}

// CropBlock.getGrowthSpeed: the ground under the crop and around it - farmland counts, wet farmland
// three times, what is around a quarter - and half of that where the same crop stands on both
// sides of it along both axes, or at a corner. In float, as written.
float Game::growth_speed(u32 block, BlockPos pos) const {
    float speed = 1.0f;
    for (i32 xx = -1; xx <= 1; ++xx) {
        for (i32 zz = -1; zz <= 1; ++zz) {
            float ground = 0.0f;
            const BlockState below = state_for_client({pos.x + xx, pos.y - 1, pos.z + zz});
            if (st::kGrow[below] & st::kGrowsCrops) {
                ground = 1.0f;
                const BlockInfo& info = world::block_info_of(below);  // getValueOrElse(FarmlandBlock.MOISTURE, 0)
                if (info.kind == block_kind::kFarmland && below > info.first_state) ground = 3.0f;
            }
            if (xx != 0 || zz != 0) ground = ground / 4.0f;
            speed = speed + ground;
        }
    }
    const auto same = [&](i32 dx, i32 dz) { return world::block_of(state_for_client({pos.x + dx, pos.y, pos.z + dz})) == block; };
    const bool horizontal = same(-1, 0) || same(1, 0);
    const bool vertical = same(0, -1) || same(0, 1);
    if (horizontal && vertical)
        speed = speed / 2.0f;
    else if (same(-1, -1) || same(1, -1) || same(1, 1) || same(-1, 1))
        speed = speed / 2.0f;
    return speed;
}

// CropBlock.canSurvive: "hasSufficientLight(level, pos) && super.canSurvive(...)".
bool Game::crop_survives(const BlockInfo&, BlockPos pos) const {
    return raw_brightness(pos, 0) >= 8 && (st::kGrow[state_for_client({pos.x, pos.y - 1, pos.z})] & st::kSupportsCrops) != 0;
}

// CropBlock.randomTick - and BeetrootBlock's and TorchflowerCropBlock's, which leave one tick in
// three out before anything is asked: in the light, a stage older by a chance its ground decides.
void Game::tick_crop(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    if ((info.alt[1] & 0x100) && random_int(3) == 0) return;  // "if (random.nextInt(3) != 0) super.randomTick(...)"
    if (raw_brightness(pos, 0) < 9) return;
    const u32 age = state - info.first_state;
    if (age >= (info.alt[1] & 0xFFu)) return;
    const float speed = growth_speed(world::block_of(state), pos);
    if (random_int(static_cast<u32>(static_cast<i32>(25.0f / speed) + 1)) != 0) return;
    // getStateForAge: the torchflower's crop has two states, and is the flower at its third age.
    set_block(pos, age + 1 < info.state_count ? static_cast<BlockState>(state + 1) : info.alt[2], kUpdateClients);
}

// StemBlock.randomTick: it grows as a crop does; grown, it tries one side at a tick - air there, over
// ground a fruit lies on - puts its fruit there and is the attached stem that points to it.
void Game::tick_stem(BlockState state, BlockPos pos) {
    if (raw_brightness(pos, 0) < 9) return;
    const BlockInfo& info = world::block_info_of(state);
    const float speed = growth_speed(world::block_of(state), pos);
    if (random_int(static_cast<u32>(static_cast<i32>(25.0f / speed) + 1)) != 0) return;
    if (state - info.first_state < 7) {
        set_block(pos, static_cast<BlockState>(state + 1), kUpdateClients);
        return;
    }
    static constexpr u8 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth,
                                          world::kWest};  // Direction.Plane.HORIZONTAL
    const u32 dir = kHorizontal[random_int(4)];
    const BlockPos to{pos.x + world::kStepX[dir], pos.y, pos.z + world::kStepZ[dir]};
    if (!world::is_air(state_for_client(to)) || !(st::kGrow[state_for_client({to.x, to.y - 1, to.z})] & st::kSupportsStemFruit))
        return;
    set_block(to, info.alt[0]);
    set_block(pos, static_cast<BlockState>(info.alt[1] + (dir - world::kNorth)));  // `facing`: north, south, west, east
}

// BoneMealItem.useOn -> growCrop: what the block that was clicked makes of it - if it takes bone meal now
// (isValidBonemealTarget) it is used up, whether it helped or not (isBonemealSuccess: of these, always),
// and seen and heard to (level event 1505). A crop is two to five stages older (CropBlock.growCrops; a
// beetroot a third of that, the torchflower's one); a stem too, and grown it has a random tick of its own
// at once (StemBlock.performBonemeal).
Game::Used Game::use_bone_meal(u32, const sb::UseItemOn& u) {
    const BlockPos pos = u.pos;
    const BlockState state = state_for_client(pos);
    const BlockInfo& info = world::block_info_of(state);
    const u32 age = state - info.first_state;
    switch (info.kind) {
        case block_kind::kCrop: {
            const u32 top = info.alt[1] & 0xFFu;
            if (age >= top) return Used::kPass;
            u32 by = 1;
            if (!(info.alt[1] & 0x400)) by = random_int(4) + 2;  // Mth.nextInt(level.getRandom(), 2, 5)
            if (info.alt[1] & 0x200) by /= 3;
            const u32 to = std::min(top, age + by);
            set_block(pos, to < info.state_count ? static_cast<BlockState>(info.first_state + to) : info.alt[2], kUpdateClients);
            break;
        }
        case block_kind::kStem: {
            if (age == 7) return Used::kPass;
            const u32 to = std::min<u32>(7, age + random_int(4) + 2);
            const BlockState now = static_cast<BlockState>(info.first_state + to);
            set_block(pos, now, kUpdateClients);
            if (to == 7) tick_stem(now, pos);
            break;
        }
        default:  // what grows by itself (server/growers.cpp) - or a BonemealableBlock that is not ported for it
            if (meal_grower(state, info, pos)) break;
            // ...and where the block takes none: growWaterPlant, on the whole face of it that was clicked - into
            // the water there (server/water_plants.cpp). SUCCESS: its own client swung the arm already.
            if (world::face_sturdy(state, u.direction)) {
                const BlockPos beside{pos.x + world::kStepX[u.direction], pos.y + world::kStepY[u.direction],
                                      pos.z + world::kStepZ[u.direction]};
                if (grow_water_plant(beside, u.direction)) {
                    level_event(1505, beside, 15);
                    return Used::kSuccess;
                }
            }
            return Used::kPass;
    }
    level_event(1505, pos, 15);  // LevelEvent.PARTICLES_AND_SOUND_PLANT_GROWTH
    return Used::kSuccessServer;
}

}  // namespace server
