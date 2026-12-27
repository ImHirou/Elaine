// SPDX-License-Identifier: GPL-3.0-or-later
// Farmland, and what grows on it: wheat, carrots, potatoes, beetroots, the torchflower's crop - and
// the stems of pumpkins and melons, which put their fruit beside them (StemBlock.randomTick).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   FarmlandBlock (canSurvive, randomTick, isNearWater, shouldMaintainFarmland, turnToBaseBlock, fallOn)
//   Block.pushEntitiesUp
//   CropBlock (randomTick, getGrowthSpeed, canSurvive, hasSufficientLight, getStateForAge),
//   BeetrootBlock and TorchflowerCropBlock (randomTick)
//   PitcherCropBlock (canSurvive, updateShape, randomTick, grow, canGrow, canGrowInto, getLowerHalf and the
//   three of BonemealableBlock) - the rest of it is DoublePlantBlock's (server/blocks/double_plants.cpp)
//
// What a state is to them is a bit of it (state::kGrow: the tags #grows_crops and
// #maintains_farmland, #supports_crops), and what a crop grows to is its
// block's (BlockInfo::alt). A crop asks for light without what the night takes of the sky
// (getRawBrightness(pos, 0)): it grows by night under an open sky.
//
// What is NOT here:
//   * spawn protection: any player that is large enough tramples;
// What a ravager does to a crop (CropBlock.entityInside, PitcherCropBlock's) is its own: server/mobs/mob_ravager.cpp.
#include "server/game.hpp"

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

// PitcherCropBlock's state: age (0..4), half (upper, lower). Two blocks from its third age on (isDouble).
constexpr u32 kPitcherMaxAge = 4, kPitcherDoubleAge = 3;
u32 pitcher_age(BlockState state, const BlockInfo& info) { return (state - info.first_state) / props::pitcher_crop::kAgeStride; }
bool pitcher_lower(BlockState state, const BlockInfo& info) {
    return info.kind == block_kind::kPitcherCrop && (state - info.first_state) % props::pitcher_crop::kAgeStride == 1;
}

}  // namespace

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

// FarmlandBlock.randomTick: wet through near water or where it rains on it, a step drier without, and dirt
// again when it has dried out with nothing on it that keeps it. (Of the two the rain is asked first here, for
// it is the shorter question; neither draws.)
void Game::tick_farmland(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    const u32 moisture = state - info.first_state;
    if (raining_at({pos.x, pos.y + 1, pos.z}) || near_water(pos)) {
        if (moisture < 7) set_block(pos, static_cast<BlockState>(info.first_state + 7), kUpdateClients);
    } else if (moisture > 0) {
        set_block(pos, static_cast<BlockState>(state - 1), kUpdateClients);
    } else if (!(st::kGrow[state_for_client({pos.x, pos.y + 1, pos.z})] & st::kMaintainsFarmland)) {
        turn_to_base_block(state, pos);
    }
}

// FarmlandBlock.turnToBaseBlock: Block.pushEntitiesUp - whatever stands in the sixteenth of a block
// that dirt has more than farmland is put on top of it - then the dirt.
void Game::turn_to_base_block(BlockState state, BlockPos pos, u32 by) {
    push_entities_up(pos, 0.9375);
    set_block(pos, world::block_info_of(state).alt[0]);
    game_event(events::kBlockChange, pos, by, world::block_info_of(state).alt[0]);
}

// Block.pushEntitiesUp, of a block that is whole from now and was so up to `from` of its height: whatever stands
// in what it gained is put on top of it.
void Game::push_entities_up(BlockPos pos, double from) {
    push_entities_up({{static_cast<double>(pos.x), static_cast<double>(pos.y) + from, static_cast<double>(pos.z)},
                      {static_cast<double>(pos.x) + 1.0, static_cast<double>(pos.y) + 1.0, static_cast<double>(pos.z) + 1.0}});
}
// ...of what a block gained, a box up to its top (an eye in its frame: server/blocks/portal_blocks.cpp).
void Game::push_entities_up(const world::Aabb& gained) {
    entities_in(gained, item_scratch_);
    for (u32& found : item_scratch_) found = ents_.slot[found];  // (where a teleport puts one may be another row's)
    for (const u32 slot : item_scratch_) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone) continue;
        // "teleportRelative(0, 1 + Shapes.collide(Y, box.move(0, 1, 0), [gained], -1), 0)": a block up, and
        // down again onto the dirt - for what has its feet in the block; anything else comes down as far.
        const double feet = ents_.y[row], top = gained.max[1];
        const double down = feet + 1.0 >= top ? std::max(-1.0, -((feet + 1.0) - top)) : -1.0;
        const double up = 1.0 + (std::abs(down) < 1.0e-7 ? 0.0 : down);
        if (up == 0.0) continue;
        // (ServerPlayer.teleportRelative does not reset where its connection has a player, as a command's teleport does.)
        const bool player = row < players_.size();
        const std::array<double, 3> began = player ? players_[row].first_good : std::array<double, 3>{};
        teleport(row, ents_.x[row], feet + up, ents_.z[row], kRelAll, ents_.yaw[row], ents_.pitch[row], false, nullptr, false,
                 true);
        if (player) players_[row].first_good = began;
    }
}

// FarmlandBlock.fallOn, before Block's: the further the fall the likelier, what lives and is
// large enough - a player, a cow; not a chicken, not a calf - tramples the farmland it comes down on: whoever is no
// player, while the rule mob_griefing holds.
void Game::trample(u32 row, BlockPos pos, double distance) {
    if (!(static_cast<double>(random_float()) < distance - 0.5) || !living(row)) return;
    if (!mob_griefing_ && row >= players_.size()) return;
    const BlockState state = state_for_client(pos);
    if (world::block_info_of(state).kind != block_kind::kFarmland) return;
    const PoseSize size = size_of(row);
    if (size.width * size.width * size.height > 0.512f) turn_to_base_block(state, pos, row);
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

// PitcherCropBlock.canSurvive: the lower half in the light a crop asks for - and then DoublePlantBlock's: the
// lower half on what a crop stands on (mayPlaceOn), the upper one on the lower.
bool Game::pitcher_crop_survives(BlockState state, const BlockInfo& info, BlockPos pos) const {
    const BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    if (!pitcher_lower(state, info)) return pitcher_lower(below, world::block_info_of(below));
    return raw_brightness(pos, 0) >= 8 && (st::kGrow[below] & st::kSupportsCrops) != 0;
}

// PitcherCropBlock.updateShape: a plant of two blocks once it is one (DoublePlantBlock's) - before that a
// plant, which looks whether it can stay whatever changed.
BlockState Game::pitcher_crop_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir, BlockState neighbour) const {
    if (pitcher_age(state, info) >= kPitcherDoubleAge) return double_plant_update(state, info, pos, dir, neighbour);
    return can_survive(state, pos) ? state : world::kAir;
}

// PitcherCropBlock.grow, behind canGrow: the lower half an age older - a change no neighbour hears of - and from
// the third age its upper half over it, where there is room for it: air, or the upper half that is there.
// False where it cannot grow.
bool Game::grow_pitcher_crop(BlockState lower, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(lower);
    const u32 age = pitcher_age(lower, info);
    if (age >= kPitcherMaxAge || raw_brightness(pos, 0) < 8 || pos.y + 1 > world_.max_y()) return false;
    const BlockPos above{pos.x, pos.y + 1, pos.z};
    if (age + 1 >= kPitcherDoubleAge) {  // canGrowInto
        const BlockState over = state_for_client(above);
        if (!world::is_air(over) && world::block_of(over) != world::block_of(lower)) return false;
    }
    const BlockState grown = static_cast<BlockState>(lower + props::pitcher_crop::kAgeStride);
    set_block(pos, grown, kUpdateClients);
    if (age + 1 >= kPitcherDoubleAge) set_block(above, static_cast<BlockState>(grown - 1));  // (half: upper, lower)
    return true;
}

// PitcherCropBlock.randomTick - of the lower half that is not grown (isRandomlyTicking): an age older by the
// chance its ground gives a crop. (No light is asked before the draw: canGrow asks for it.)
void Game::tick_pitcher_crop(BlockState state, BlockPos pos) {
    const float speed = growth_speed(world::block_of(state), pos);
    if (random_int(static_cast<u32>(static_cast<i32>(25.0f / speed) + 1)) == 0) grow_pitcher_crop(state, pos);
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
    if (!world::is_air(state_for_client(to)) ||
        !world::is(state_for_client({to.x, to.y - 1, to.z}), info.alt[0] == gen::block::kPumpkin
                                                                 ? world::tag::block::kSupportsPumpkinStemFruit
                                                                 : world::tag::block::kSupportsMelonStemFruit))
        return;
    set_block(to, info.alt[0]);
    set_block(pos, static_cast<BlockState>(info.alt[1] + (dir - world::kNorth)));  // `facing`: north, south, west, east
}

// BoneMealItem.growCrop: what the block at `pos` makes of bone meal - if it takes any now (isValidBonemealTarget) one is used
// up, whether it helped or not (isBonemealSuccess: of these, always). A crop is two to five stages older (CropBlock.growCrops;
// a beetroot a third of that, the torchflower's one); a stem too, and grown it has a random tick of its own at once
// (StemBlock.performBonemeal). False: it takes none.
bool Game::grow_crop(BlockPos pos) {
    const BlockState state = state_for_client(pos);
    const BlockInfo& info = world::block_info_of(state);
    const u32 age = state - info.first_state;
    switch (info.kind) {
        case block_kind::kCrop: {
            const u32 top = info.alt[1] & 0xFFu;
            if (age >= top) return false;
            u32 by = 1;
            if (!(info.alt[1] & 0x400)) by = random_int(4) + 2;  // Mth.nextInt(level.getRandom(), 2, 5)
            if (info.alt[1] & 0x200) by /= 3;
            const u32 to = std::min(top, age + by);
            set_block(pos, to < info.state_count ? static_cast<BlockState>(info.first_state + to) : info.alt[2], kUpdateClients);
            return true;
        }
        case block_kind::kStem: {
            if (age == 7) return false;
            const u32 to = std::min<u32>(7, age + random_int(4) + 2);
            const BlockState now = static_cast<BlockState>(info.first_state + to);
            set_block(pos, now, kUpdateClients);
            if (to == 7) tick_stem(now, pos);
            return true;
        }
        case block_kind::kPitcherCrop: {  // PitcherCropBlock: either half is clicked, the lower one grows an age (getLowerHalf)
            BlockPos lower = pos;
            if (!pitcher_lower(state, info)) lower.y -= 1;
            const BlockState there = state_for_client(lower);
            return pitcher_lower(there, world::block_info_of(there)) && grow_pitcher_crop(there, lower);
        }
        default:  // what grows by itself (server/blocks/growers.cpp) - or a BonemealableBlock that is not ported for it
            return meal_grower(state, info, pos);
    }
}

// BoneMealItem.useOn: the block that was clicked grows - seen and heard to (level event 1505) - or, where it takes none,
// growWaterPlant on the whole face of it that was clicked: into the water there (server/blocks/water_plants.cpp) - SUCCESS: its
// own client swung the arm already.
Game::Used Game::use_bone_meal(u32 pi, const sb::UseItemOn& u) {
    const BlockPos pos = u.pos;
    const BlockState state = state_for_client(pos);
    // "boneMealStack.causeUseVibration(player, ITEM_INTERACT_FINISH)", behind "itemStack.shrink(1)": the last of it is not heard,
    // nor is a creative player's one.
    const auto heard = [&] {
        const Inventory& inv = players_[pi].menu.inv;
        const ItemStack& meal = u.hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
        if (meal.count() > 1) use_vibration(pi, meal, events::kItemInteractFinish);
    };
    if (grow_crop(pos)) {
        heard();
        level_event(1505, pos, 15);  // LevelEvent.PARTICLES_AND_SOUND_PLANT_GROWTH
        return Used::kSuccessServer;
    }
    if (!world::face_sturdy(state, u.direction)) return Used::kPass;
    const BlockPos beside{pos.x + world::kStepX[u.direction], pos.y + world::kStepY[u.direction],
                          pos.z + world::kStepZ[u.direction]};
    if (!grow_water_plant(beside, u.direction)) return Used::kPass;
    heard();
    level_event(1505, beside, 15);
    return Used::kSuccess;
}

}  // namespace server
