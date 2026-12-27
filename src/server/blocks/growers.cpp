// SPDX-License-Identifier: GPL-3.0-or-later
// What grows by itself, where it stands: sugar cane and the cactus; kelp, the vines of the nether and of
// the caves; the berry bush, cocoa, the vine; bamboo; mushrooms; the chorus.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   SugarCaneBlock, CactusBlock (canSurvive, randomTick)
//   GrowingPlantBlock, GrowingPlantHeadBlock, GrowingPlantBodyBlock (canSurvive, updateShape, randomTick,
//   getStateForPlacement, the three of BonemealableBlock), KelpBlock, NetherVines, CaveVines (use),
//   CaveVinesBlock, BlockUtil.getTopConnectedBlock
//   SweetBerryBushBlock (randomTick, useItemOn, useWithoutItem, performBonemeal)
//   CocoaBlock (canSurvive, updateShape, randomTick, getStateForPlacement)
//   VineBlock (all of it), MultifaceBlock.canAttachTo
//   BambooSaplingBlock, BambooStalkBlock (all of both but their shapes: world/collide.cpp, world::outline_offset)
//   MushroomBlock (canSurvive, randomTick, canSpread)
//   ChorusFlowerBlock (canSurvive, updateShape, randomTick), ChorusPlantBlock (canSurvive, updateShape,
//   getStateWithConnections)
// Their place in the hooks - who is asked what when a block changes, a tick comes due, a random tick falls -
// is server/blocks/block_updates.cpp; "gone, a tick on, where it cannot stand" is written there once for all of them.
//
// What a state is to them is a bit of it (state::kHolds, kGrow, kFaceFull: tags, mostly); what one is itself -
// which way it grows, how likely, what its other block is - is its block's (BlockInfo::alt, gen_game.GROWING).
//
// What is NOT here:
//   * a chorus flower that an arrow breaks (onProjectileHit), and the plant a feature makes (generatePlant);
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
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

constexpr u32 kColumnHeight = 3;   // SugarCaneBlock.randomTick, CactusBlock.MAX_CACTUS_GROWING_HEIGHT
constexpr u32 kColumnAge = 15;     // BlockStateProperties.AGE_15
constexpr u32 kFlowerAge = 8;      // CactusBlock.ATTEMPT_GROW_CACTUS_FLOWER_AGE
constexpr u32 kHeadAge = 25;       // GrowingPlantHeadBlock.MAX_AGE
constexpr u32 kBambooHeight = 16;  // BambooStalkBlock.MAX_HEIGHT
constexpr i32 kNearSide = 4;       // VineBlock / MushroomBlock.SEARCH_RADIUS
constexpr u32 kNearMost = 4;       // ...MAX_NEIGHBORS_TO_GROW
constexpr u32 kDeadAge = 5;        // ChorusFlowerBlock.DEAD_AGE

constexpr u8 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};       // Direction.Plane.HORIZONTAL
constexpr u8 kClockwise[6] = {0, 0, world::kEast, world::kWest, world::kNorth, world::kSouth};  // Direction.getClockWise

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

// ---- a GrowingPlantHeadBlock and its body (BlockInfo::alt of either: gen.py)
struct Growing {
    u32 dir;        // growthDirection
    bool kelp;      // KelpBlock's canGrowInto and canAttachTo: water, and no magma
    bool berries;   // CaveVines.BERRIES (true, false): the last property of both
    double chance;  // growPerTickProbability
    const BlockInfo* head;
    const BlockInfo* body;
    u32 head_block, body_block;

    explicit Growing(const BlockInfo& info) {
        const BlockInfo& other = world::block_info_of(info.alt[0]);
        const bool is_head = info.kind == block_kind::kGrowHead;
        dir = (info.alt[1] & 1) ? world::kDown : world::kUp;
        kelp = (info.alt[1] & 2) != 0;
        berries = (info.alt[1] & 4) != 0;
        chance = static_cast<double>(info.alt[1] >> 8) / 100.0;
        head = is_head ? &info : &other;
        body = is_head ? &other : &info;
        head_block = world::block_of(static_cast<BlockState>(head->first_state));
        body_block = world::block_of(static_cast<BlockState>(body->first_state));
    }
    bool part(BlockState s) const { return world::block_of(s) == head_block || world::block_of(s) == body_block; }
    bool has_berries(BlockState s) const { return berries && (s - world::block_info_of(s).first_state) % 2 == 0; }
    u32 age(BlockState s) const { return (s - head->first_state) / head->alt[2]; }
    BlockState head_state(u32 age, bool with) const {
        return static_cast<BlockState>(head->first_state + age * head->alt[2] + (berries && !with ? 1 : 0));
    }
    BlockState body_state(bool with) const { return static_cast<BlockState>(body->first_state + (berries && !with ? 1 : 0)); }
    // canGrowInto: KelpBlock "state.is(Blocks.WATER)", the others "state.isAir()".
    bool grows_into(BlockState s) const {
        return kelp ? world::block_of(s) == world::block_of(static_cast<BlockState>(gen::block::kWater)) : world::is_air(s);
    }
};

// ---- VineBlock's state: east, north, south, up, west - each (true, false). A face is a bit here, set where it is there.
constexpr u32 kVineAll = props::vine::kEastStride | props::vine::kNorthStride | props::vine::kSouthStride |
                         props::vine::kUpStride | props::vine::kWestStride;
constexpr u32 kVineSides = kVineAll & ~props::vine::kUpStride;
constexpr u8 kVineFace[6] = {0,
                             props::vine::kUpStride,
                             props::vine::kNorthStride,
                             props::vine::kSouthStride,
                             props::vine::kWestStride,
                             props::vine::kEastStride};  // by Direction
u32 vine_faces(BlockState s, const BlockInfo& info) { return kVineAll - (s - info.first_state); }
BlockState vine_state(const BlockInfo& info, u32 faces) { return static_cast<BlockState>(info.first_state + (kVineAll - faces)); }

// ---- ChorusPlantBlock's (PipeBlock): down, east, north, south, up, west.
namespace cp = props::chorus_plant;
constexpr u32 kChorusAll =
    cp::kDownStride | cp::kEastStride | cp::kNorthStride | cp::kSouthStride | cp::kUpStride | cp::kWestStride;
constexpr u8 kChorusArm[6] = {cp::kDownStride,  cp::kUpStride,   cp::kNorthStride,
                              cp::kSouthStride, cp::kWestStride, cp::kEastStride};

// ---- BambooStalkBlock's: age (0, 1), leaves (none, small, large), stage (0, 1).
namespace bb = props::bamboo;
constexpr u32 kLeavesNone = 0, kLeavesSmall = 1, kLeavesLarge = 2;
BlockState bamboo_state(u32 age, u32 leaves, u32 stage) {
    return static_cast<BlockState>(world::block_info_of(static_cast<BlockState>(gen::block::kBamboo)).first_state +
                                   age * bb::kAgeStride + leaves * bb::kLeavesStride + stage * bb::kStageStride);
}
bool is_bamboo(BlockState s) { return world::block_info_of(s).kind == block_kind::kBamboo; }
u32 bamboo_part(BlockState s, u32 stride, u32 values) { return (s - world::block_info_of(s).first_state) / stride % values; }
u32 bamboo_age(BlockState s) { return bamboo_part(s, bb::kAgeStride, 2); }
u32 bamboo_leaves(BlockState s) { return bamboo_part(s, bb::kLeavesStride, 3); }
u32 bamboo_stage(BlockState s) { return bamboo_part(s, bb::kStageStride, 2); }

}  // namespace

// ---------------------------------------------------------------------------- sugar cane, the cactus

// SugarCaneBlock.canSurvive: on sugar cane - or on what holds it, with water (or frosted ice) beside that block.
bool Game::sugar_cane_survives(BlockPos pos) const {
    const BlockPos below{pos.x, pos.y - 1, pos.z};
    const BlockState under = state_for_client(below);
    if (world::block_info_of(under).kind == block_kind::kSugarCane) return true;
    if (!(st::kHolds[under] & st::kSupportsSugarCane)) return false;
    for (const u32 dir : kHorizontal)
        if (st::kHolds[state_for_client(step(below, dir))] & st::kWetsSugarCane) return true;
    return false;
}

// CactusBlock.canSurvive: nothing solid beside it, and no lava; on a cactus or on what holds one; no liquid on it.
bool Game::cactus_survives(BlockPos pos) const {
    for (const u32 dir : kHorizontal) {
        const BlockState beside = state_for_client(step(pos, dir));
        if (world::is_solid(beside) || (world::fluid::kFlags[st::kFluid[beside]] & world::fluid::kInLava)) return false;
    }
    const BlockState under = state_for_client({pos.x, pos.y - 1, pos.z});
    if (world::block_info_of(under).kind != block_kind::kCactus && !(st::kHolds[under] & st::kSupportsCactus)) return false;
    return !(st::kHolds[state_for_client({pos.x, pos.y + 1, pos.z})] & st::kLiquid);
}

// SugarCaneBlock.randomTick and CactusBlock.randomTick: under air, the top of a column that is not three high yet
// is a stage older - and at its last stage puts one more of itself on top, and is young again. A cactus
// of any height may put its flower there instead, half way.
void Game::tick_column(BlockState state, BlockPos pos) {
    const BlockPos above{pos.x, pos.y + 1, pos.z};
    if (!world::is_air(state_for_client(above))) return;
    const BlockInfo& info = world::block_info_of(state);
    const u32 block = world::block_of(state);
    const u32 age = state - info.first_state;
    const auto same_below = [&](u32 down) {
        return world::block_of(state_for_client({pos.x, pos.y - static_cast<i32>(down), pos.z})) == block;
    };
    u32 height = 1;
    if (info.kind == block_kind::kSugarCane) {
        while (same_below(height)) ++height;
        if (height >= kColumnHeight) return;
        if (age == kColumnAge) {
            set_block(above, info.default_state);
            set_block(pos, static_cast<BlockState>(info.first_state), kUpdateAged);
        } else {
            set_block(pos, static_cast<BlockState>(state + 1), kUpdateAged);
        }
        return;
    }
    while (same_below(height))
        if (++height == kColumnHeight && age == kColumnAge) return;
    if (age == kFlowerAge && cactus_survives(above)) {  // "this.canSurvive(this.defaultBlockState(), level, pos.above())"
        const double chance = height >= kColumnHeight ? 0.25 : 0.1;
        if (!(random_double() > chance)) set_block(above, static_cast<BlockState>(gen::block::kCactusFlower));
    } else if (age == kColumnAge && height < kColumnHeight) {
        set_block(above, info.default_state);
        // (...then "level.neighborChanged(newState, above, this, null, false)": a cactus has no neighborChanged.)
        set_block(pos, static_cast<BlockState>(info.first_state), kUpdateAged);
    }
    if (age < kColumnAge) set_block(pos, static_cast<BlockState>(state + 1), kUpdateAged);
}

// ---------------------------------------------------------------------------- the hooks

// BlockBehaviour.canSurvive of the classes of this file.
bool Game::grower_survives(BlockState state, const BlockInfo& info, BlockPos pos) const {
    const BlockState under = state_for_client({pos.x, pos.y - 1, pos.z});
    switch (info.kind) {
        case block_kind::kSugarCane: return sugar_cane_survives(pos);
        case block_kind::kCactus: return cactus_survives(pos);
        case block_kind::kGrowHead:
        case block_kind::kGrowBody: {
            // GrowingPlantBlock.canSurvive: on more of itself, or on a whole face of what it grows from - which
            // is not what its class refuses (canAttachTo: kelp on magma).
            const Growing g(info);
            const BlockState from = state_for_client(step(pos, world::opposite(g.dir)));
            if (g.kelp && (st::kHolds[from] & st::kCannotSupportKelp)) return false;
            return g.part(from) || world::face_sturdy(from, g.dir);
        }
        case block_kind::kCocoa:  // CocoaBlock.canSurvive: the block it faces holds it (a jungle log)
            return (st::kHolds[state_for_client(
                        step(pos, world::kNorth + (state - info.first_state) % props::cocoa::kAgeStride))] &
                    st::kSupportsCocoa) != 0;
        case block_kind::kVine: return vine_updated(vine_faces(state, info), pos) != 0;  // "hasFaces(getUpdatedState(...))"
        case block_kind::kBambooSapling:
        case block_kind::kBamboo: return (st::kHolds[under] & st::kSupportsBamboo) != 0;
        case block_kind::kSmallMushroom:
            // MushroomBlock.canSurvive: on mycelium and its like in any light, else in the dark on what is solid all through.
            if (st::kGrow[under] & st::kMushroomGround) return true;
            return raw_brightness(pos, 0) < 13 && (st::kFaceFull[under] & st::kSolidRender);
        case block_kind::kChorusFlower: {
            // ChorusFlowerBlock.canSurvive: on its plant or on end stone - or over air, beside one plant and nothing else.
            if (world::block_info_of(under).kind == block_kind::kChorusPlant || (st::kGrow[under] & st::kSupportsChorus))
                return true;
            if (!world::is_air(under)) return false;
            bool one = false;
            for (const u32 dir : kHorizontal) {
                const BlockState beside = state_for_client(step(pos, dir));
                if (world::block_info_of(beside).kind == block_kind::kChorusPlant) {
                    if (one) return false;
                    one = true;
                } else if (!world::is_air(beside)) {
                    return false;
                }
            }
            return one;
        }
        case block_kind::kChorusPlant: {
            // ChorusPlantBlock.canSurvive: on its own kind or end stone - or, with air above or below, beside a
            // plant that stands on one of the two.
            const bool between = !world::is_air(state_for_client({pos.x, pos.y + 1, pos.z})) && !world::is_air(under);
            const auto holds = [](BlockState s) {
                return world::block_info_of(s).kind == block_kind::kChorusPlant ||
                       world::is(s, world::tag::block::kSupportsChorusPlant);
            };
            for (const u32 dir : kHorizontal) {
                const BlockPos at = step(pos, dir);
                if (world::block_info_of(state_for_client(at)).kind != block_kind::kChorusPlant) continue;
                if (between) return false;
                if (holds(state_for_client({at.x, at.y - 1, at.z}))) return true;
            }
            return holds(under);
        }
        default: return true;
    }
}

// BlockBehaviour.updateShape of the same (the berry bush and the mushroom are plants: VegetationBlock's).
BlockState Game::grower_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir, BlockState neighbour) {
    switch (info.kind) {
        case block_kind::kSugarCane:
        case block_kind::kCactus:  // where it cannot stand it breaks, a tick on
            if (!grower_survives(state, info, pos)) schedule_tick(pos, state, 1);
            return state;
        case block_kind::kGrowHead: {
            // GrowingPlantHeadBlock.updateShape: with more of the plant ahead of it, it is the body.
            const Growing g(info);
            if (dir == world::opposite(g.dir)) {
                if (!grower_survives(state, info, pos))
                    schedule_tick(pos, state, 1);
                else if (g.part(state_for_client(step(pos, g.dir))))
                    return g.body_state(g.has_berries(state));
            }
            if (dir == g.dir && g.part(neighbour)) return g.body_state(g.has_berries(state));
            if (g.kelp) schedule_fluid_tick(pos, world::fluid::kWater, fluid_rules(world::fluid::kWaterFamily).tick_delay);
            return state;
        }
        case block_kind::kGrowBody: {
            // GrowingPlantBodyBlock.updateShape: with nothing of the plant ahead of it, it is a head - of an age that is drawn.
            const Growing g(info);
            if (dir == world::opposite(g.dir) && !grower_survives(state, info, pos)) schedule_tick(pos, state, 1);
            if (dir == g.dir && !g.part(neighbour)) return g.head_state(random_int(kHeadAge), g.has_berries(state));
            if (g.kelp) schedule_fluid_tick(pos, world::fluid::kWater, fluid_rules(world::fluid::kWaterFamily).tick_delay);
            return state;
        }
        case block_kind::kCocoa:
            return dir == world::kNorth + (state - info.first_state) % props::cocoa::kAgeStride &&
                           !grower_survives(state, info, pos)
                       ? world::kAir
                       : state;
        case block_kind::kVine: {  // VineBlock.updateShape: the faces that still hold; none - gone. (Not for what is under it.)
            if (dir == world::kDown) return state;
            const u32 faces = vine_updated(vine_faces(state, info), pos);
            return faces ? vine_state(info, faces) : world::kAir;
        }
        case block_kind::kBambooSapling:  // BambooSaplingBlock: a stalk on it makes it one
            if (!grower_survives(state, info, pos)) return world::kAir;
            return dir == world::kUp && is_bamboo(neighbour) ? static_cast<BlockState>(gen::block::kBamboo) : state;
        case block_kind::kBamboo:  // BambooStalkBlock: thick under what is thick
            if (!grower_survives(state, info, pos)) schedule_tick(pos, state, 1);
            if (dir == world::kUp && is_bamboo(neighbour) && bamboo_age(neighbour) > bamboo_age(state))
                return static_cast<BlockState>(state + bb::kAgeStride);
            return state;
        case block_kind::kChorusFlower:
            if (dir != world::kUp && !grower_survives(state, info, pos)) schedule_tick(pos, state, 1);
            return state;
        case block_kind::kChorusPlant: {
            // ChorusPlantBlock.updateShape: an arm towards its own kind, a flower, and end stone under it.
            if (!grower_survives(state, info, pos)) {
                schedule_tick(pos, state, 1);
                return state;
            }
            const u32 kind = world::block_info_of(neighbour).kind;
            const bool joins = kind == block_kind::kChorusPlant || kind == block_kind::kChorusFlower ||
                               (dir == world::kDown && world::is(neighbour, world::tag::block::kSupportsChorusPlant));
            const u32 arms = (kChorusAll - (state - info.first_state)) & ~static_cast<u32>(kChorusArm[dir]);
            return static_cast<BlockState>(info.first_state + (kChorusAll - (arms | (joins ? kChorusArm[dir] : 0u))));
        }
        default: return state;
    }
}

// BlockBehaviour.randomTick of the same.
void Game::tick_grower(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    const BlockPos above{pos.x, pos.y + 1, pos.z};
    switch (info.kind) {
        case block_kind::kSugarCane:
        case block_kind::kCactus: tick_column(state, pos); break;
        case block_kind::kGrowHead: {
            // GrowingPlantHeadBlock.randomTick: by its chance, one block on - a head a stage older (cave vines: with
            // berries one time in nine or so, CaveVinesBlock.getGrowIntoState) - where there is room for it.
            const Growing g(info);
            const u32 age = g.age(state);
            if (age >= kHeadAge || !(random_double() < g.chance)) break;
            const BlockPos to = step(pos, g.dir);
            if (!g.grows_into(state_for_client(to))) break;
            set_block(to, g.head_state(age + 1, g.berries && random_float() < 0.11f));
            break;
        }
        case block_kind::kBerryBush:  // SweetBerryBushBlock.randomTick
            if (state - info.first_state < 3 && random_int(5) == 0 && raw_brightness(above, 0) >= 9) {
                set_block(pos, static_cast<BlockState>(state + 1), kUpdateClients);
                game_event(events::kBlockChange, pos, kNone, static_cast<BlockState>(state + 1));
            }
            break;
        case block_kind::kCocoa:  // CocoaBlock.randomTick
            if (random_int(5) == 0 && (state - info.first_state) / props::cocoa::kAgeStride < 2)
                set_block(pos, static_cast<BlockState>(state + props::cocoa::kAgeStride), kUpdateClients);
            break;
        case block_kind::kVine: tick_vine(state, pos); break;
        case block_kind::kBambooSapling:  // BambooSaplingBlock.randomTick -> growBamboo: a stalk with small leaves on it
            if (random_int(3) == 0 && world::is_air(state_for_client(above)) && raw_brightness(above, 0) >= 9)
                set_block(above, bamboo_state(0, kLeavesSmall, 0));
            break;
        case block_kind::kBamboo: {  // BambooStalkBlock.randomTick
            if (bamboo_stage(state) != 0) break;
            if (random_int(3) != 0 || !world::is_air(state_for_client(above)) || raw_brightness(above, 0) < 9) break;
            const u32 height = bamboo_run(pos, -1) + 1;
            if (height < kBambooHeight) grow_bamboo(state, pos, height);
            break;
        }
        case block_kind::kSmallMushroom: tick_mushroom(state, pos); break;
        case block_kind::kChorusFlower: tick_chorus_flower(state, pos); break;
        default: break;
    }
}

// ---------------------------------------------------------------------------- kelp and the vines that grow on

// GrowingPlantBlock.getStateForPlacement (KelpBlock's first: in water that fills the block, or not at all): the
// body where more of the plant is ahead, else a head of an age that is drawn.
BlockState Game::growing_for_placement(const BlockInfo& block, BlockPos at) {
    const Growing g(block);
    if (g.kelp && !(st::kHolds[state_for_client(at)] & st::kFullWater)) return world::Section::kNoState;
    if (g.part(state_for_client(step(at, g.dir)))) return g.body_state(false);
    return g.head_state(random_int(kHeadAge), false);
}

// ShearsItem.useOn, of a head ("block instanceof GrowingPlantHeadBlock") that may still grow ("!isMaxAge(state)"): it is as old
// as one gets (getMaxAgeState), and grows no more. Of anything else, Item's: nothing.
Game::Used Game::use_shears(u32 pi, const sb::UseItemOn& u) {
    const BlockState state = world_.block(u.pos.x, u.pos.y, u.pos.z);
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind != block_kind::kGrowHead) return Used::kPass;
    const Growing g(info);
    if (g.age(state) == kHeadAge) return Used::kPass;
    Criteria::item_used_on_block(*this, pi, u.pos, equipment(pi, u.hand == 0 ? item::equip::kMainhand : item::equip::kOffhand));
    // "level.playSound(player, pos, SoundEvents.GROWING_PLANT_CROP, SoundSource.BLOCKS, 1.0f, 1.0f)": to the others
    play_sound(gen::sound::kBlockGrowingPlantCrop, cb::Sound::kSourceBlocks, u.pos.x + 0.5, u.pos.y + 0.5, u.pos.z + 0.5, 1.0f,
               1.0f, pi);
    const BlockState now = g.head_state(kHeadAge, g.has_berries(state));
    set_block(u.pos, now);
    game_event(events::kBlockChange, u.pos, pi, now);
    hurt_and_break(pi, u.hand, 1);
    return Used::kSuccess;
}

// The three of BonemealableBlock for a head and for a body - which hands it on to its head
// (BlockUtil.getTopConnectedBlock) - and for cave vines, which take berries instead. False: no target.
bool Game::meal_growing(BlockState state, const BlockInfo& info, BlockPos pos) {
    const Growing g(info);
    if (g.berries) {  // CaveVinesBlock / CaveVinesPlantBlock: berries, where there are none
        if (g.has_berries(state)) return false;
        set_block(pos, static_cast<BlockState>(state - 1), kUpdateClients);
        return true;
    }
    if (info.kind == block_kind::kGrowBody) {
        do pos = step(pos, g.dir);
        while (world::block_of(state_for_client(pos)) == g.body_block);
        state = state_for_client(pos);
        if (world::block_of(state) != g.head_block) return false;
    }
    BlockPos to = step(pos, g.dir);
    const auto inside = [&](BlockPos p) { return p.y >= world_.min_y() && p.y <= world_.max_y(); };
    if (!g.grows_into(state_for_client(to)) || !inside(to)) return false;
    // performBonemeal: kelp a block, the nether's vines as many as a chance that shrinks allows (NetherVines).
    u32 blocks = 1;
    if (!g.kelp) {
        blocks = 0;
        for (double chance = 1.0; random_double() < chance; chance *= 0.826) ++blocks;
    }
    u32 age = std::min(g.age(state) + 1, kHeadAge);
    for (u32 i = 0; i < blocks && g.grows_into(state_for_client(to)) && inside(to); ++i) {
        set_block(to, g.head_state(age, false));
        to = step(to, g.dir);
        age = std::min(age + 1, kHeadAge);
    }
    return true;
}

// ---------------------------------------------------------------------------- the vine

// MultifaceBlock.canAttachTo(level, direction, neighbourPos, neighbourState): the face of the neighbour that is
// turned to the vine is whole, in its support shape or in its collision shape.
bool Game::vine_attaches(BlockPos neighbour, u32 dir) const {
    return (st::kFaceFull[state_for_client(neighbour)] >> world::opposite(dir)) & 1;
}

// VineBlock.canSupportAtFace: a block to hang on - or, of a side, the vine above with that side.
bool Game::vine_holds(BlockPos pos, u32 dir) const {
    if (dir == world::kDown) return false;
    if (vine_attaches(step(pos, dir), dir)) return true;
    if (dir == world::kUp) return false;
    const BlockState above = state_for_client({pos.x, pos.y + 1, pos.z});
    const BlockInfo& info = world::block_info_of(above);
    return info.kind == block_kind::kVine && (vine_faces(above, info) & kVineFace[dir]);
}

// VineBlock.getUpdatedState: the faces of `faces` that still hold. (The top asks the block above for the face
// it would ask of a block below: "isAcceptableNeighbour(level, abovePos, Direction.DOWN)", as written.)
u32 Game::vine_updated(u32 faces, BlockPos pos) const {
    if ((faces & props::vine::kUpStride) && !vine_attaches({pos.x, pos.y + 1, pos.z}, world::kDown))
        faces &= ~props::vine::kUpStride;
    for (const u32 dir : kHorizontal)
        if ((faces & kVineFace[dir]) && !vine_holds(pos, dir)) faces &= ~static_cast<u32>(kVineFace[dir]);
    return faces;
}

// VineBlock.getStateForPlacement: one more face onto the vine that is there, or a vine of one - the first side
// the player looks at that holds one.
BlockState Game::vine_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block, BlockPos at,
                                    bool replacing_clicked) const {
    const BlockState there = state_for_client(at);
    const bool on_vine = world::block_info_of(there).kind == block_kind::kVine;
    const u32 faces = on_vine ? vine_faces(there, block) : 0;
    u32 dirs[6];
    placement_directions(pi, u.direction, replacing_clicked, dirs);
    for (const u32 dir : dirs)
        if (dir != world::kDown && !(faces & kVineFace[dir]) && vine_holds(at, dir))
            return vine_state(block, faces | kVineFace[dir]);
    return on_vine ? there : world::Section::kNoState;
}

// VineBlock.randomTick: one time in four it tries one direction. Sideways: a face of its own where a block is,
// or - while few vines are near - a vine in the air beside it, on what holds one there. Up: its top, or a
// vine above with some of its sides. Else down: a vine below with some of its sides.
void Game::tick_vine(BlockState state, BlockPos pos) {
    if (!spread_vines_) return;
    if (random_int(4) != 0) return;
    const BlockInfo& info = world::block_info_of(state);
    const u32 faces = vine_faces(state, info);
    const u32 dir = random_int(6);  // Direction.getRandom
    const BlockPos above{pos.x, pos.y + 1, pos.z};
    const auto air = [&](BlockPos p) { return world::is_air(state_for_client(p)); };
    const auto coin = [&] { return (random() >> 63) != 0; };  // RandomSource.nextBoolean
    if (dir >= world::kNorth && !(faces & kVineFace[dir])) {
        if (!few_near(world::block_of(state), pos)) return;
        const BlockPos to = step(pos, dir);
        if (!air(to)) {
            if (vine_attaches(to, dir)) set_block(pos, vine_state(info, faces | kVineFace[dir]), kUpdateClients);
            return;
        }
        const u32 cw = kClockwise[dir], ccw = world::opposite(cw), back = world::opposite(dir);
        const bool has_cw = faces & kVineFace[cw], has_ccw = faces & kVineFace[ccw];
        const BlockPos to_cw = step(to, cw), to_ccw = step(to, ccw);
        if (has_cw && vine_attaches(to_cw, cw))
            set_block(to, vine_state(info, kVineFace[cw]), kUpdateClients);
        else if (has_ccw && vine_attaches(to_ccw, ccw))
            set_block(to, vine_state(info, kVineFace[ccw]), kUpdateClients);
        else if (has_cw && air(to_cw) && vine_attaches(step(pos, cw), back))
            set_block(to_cw, vine_state(info, kVineFace[back]), kUpdateClients);
        else if (has_ccw && air(to_ccw) && vine_attaches(step(pos, ccw), back))
            set_block(to_ccw, vine_state(info, kVineFace[back]), kUpdateClients);
        else if (static_cast<double>(random_float()) < 0.05 && vine_attaches({to.x, to.y + 1, to.z}, world::kUp))
            set_block(to, vine_state(info, props::vine::kUpStride), kUpdateClients);
        return;
    }
    if (dir == world::kUp && pos.y < world_.max_y()) {
        if (vine_holds(pos, dir)) {
            set_block(pos, vine_state(info, faces | props::vine::kUpStride), kUpdateClients);
            return;
        }
        if (air(above)) {
            if (!few_near(world::block_of(state), pos)) return;
            u32 up = faces;
            for (const u32 side : kHorizontal)
                if (coin() || !vine_attaches(step(above, side), side)) up &= ~static_cast<u32>(kVineFace[side]);
            if (up & kVineSides) set_block(above, vine_state(info, up), kUpdateClients);
            return;
        }
    }
    if (pos.y > world_.min_y()) {
        const BlockPos below{pos.x, pos.y - 1, pos.z};
        const BlockState under = state_for_client(below);
        const bool vine = world::block_info_of(under).kind == block_kind::kVine;
        if (!world::is_air(under) && !vine) return;
        const u32 before = vine ? vine_faces(under, info) : 0;
        u32 after = before;
        for (const u32 side : kHorizontal)  // copyRandomFaces
            if (coin() && (faces & kVineFace[side])) after |= kVineFace[side];
        if (after != before && (after & kVineSides)) set_block(below, vine_state(info, after), kUpdateClients);
    }
}

// VineBlock / MushroomBlock.canSpread: no more than four of the block within four blocks to each side and one
// up and down - itself among them.
bool Game::few_near(u32 block, BlockPos pos) const {
    u32 count = 0;
    for (i32 y = pos.y - 1; y <= pos.y + 1; ++y)
        for (i32 z = pos.z - kNearSide; z <= pos.z + kNearSide; ++z)
            for (i32 x = pos.x - kNearSide; x <= pos.x + kNearSide; ++x)
                if (world::block_of(state_for_client({x, y, z})) == block && ++count > kNearMost) return false;
    return true;
}

// ---------------------------------------------------------------------------- bamboo

// BambooStalkBlock.getHeightAboveUpToMax / getHeightBelowUpToMax: how many stalks stand on this one, or under it.
u32 Game::bamboo_run(BlockPos pos, i32 dy) const {
    u32 height = 0;
    while (height < kBambooHeight && is_bamboo(state_for_client({pos.x, pos.y + dy * static_cast<i32>(height + 1), pos.z})))
        ++height;
    return height;
}

// BambooStalkBlock.growBamboo: one more stalk on the top one (`height` high) - with the leaves its height asks
// for, the two under it losing theirs by one step each; thick once the stalk is; and done growing by chance from
// eleven up, and at fifteen.
void Game::grow_bamboo(BlockState state, BlockPos pos, u32 height) {
    const BlockPos below{pos.x, pos.y - 1, pos.z}, two_below{pos.x, pos.y - 2, pos.z};
    const BlockState under = state_for_client(below), under_two = state_for_client(two_below);
    u32 leaves = kLeavesNone;
    if (height >= 1) {
        if (!is_bamboo(under) || bamboo_leaves(under) == kLeavesNone) {
            leaves = kLeavesSmall;
        } else {
            leaves = kLeavesLarge;
            if (is_bamboo(under_two)) {
                set_block(below, bamboo_state(bamboo_age(under), kLeavesSmall, bamboo_stage(under)));
                set_block(two_below, bamboo_state(bamboo_age(under_two), kLeavesNone, bamboo_stage(under_two)));
            }
        }
    }
    const u32 age = bamboo_age(state) == 1 || is_bamboo(under_two) ? 1 : 0;
    const u32 stage = (height >= 11 && random_float() < 0.25f) || height == 15 ? 1 : 0;
    set_block({pos.x, pos.y + 1, pos.z}, bamboo_state(age, leaves, stage));
}

// BambooStalkBlock.getStateForPlacement: not in a fluid, and on what holds bamboo - a stalk on a shoot or on a
// stalk (thick on a thick one), a stalk under a stalk, else the shoot.
BlockState Game::bamboo_for_placement(BlockPos at) const {
    if (world::fluid_of(state_for_client(at))) return world::Section::kNoState;
    const BlockState under = state_for_client({at.x, at.y - 1, at.z});
    if (!(st::kHolds[under] & st::kSupportsBamboo)) return world::Section::kNoState;
    if (world::block_info_of(under).kind == block_kind::kBambooSapling) return bamboo_state(0, kLeavesNone, 0);
    if (is_bamboo(under)) return bamboo_state(bamboo_age(under) > 0 ? 1 : 0, kLeavesNone, 0);
    const BlockState over = state_for_client({at.x, at.y + 1, at.z});
    if (is_bamboo(over)) return bamboo_state(bamboo_age(over), kLeavesNone, 0);
    return static_cast<BlockState>(gen::block::kBambooSapling);
}

// The three of BonemealableBlock for the shoot - a stalk on it - and for a stalk: one or two more on its top,
// while it is not sixteen high, not done growing, and has air above.
bool Game::meal_bamboo(BlockState state, const BlockInfo& info, BlockPos pos) {
    const auto open = [&](BlockPos p) {
        return p.y >= world_.min_y() && p.y <= world_.max_y() && world::is_air(state_for_client(p));
    };
    if (info.kind == block_kind::kBambooSapling) {
        if (!open({pos.x, pos.y + 1, pos.z})) return false;
        set_block({pos.x, pos.y + 1, pos.z}, bamboo_state(0, kLeavesSmall, 0));
        return true;
    }
    u32 above = bamboo_run(pos, 1);
    u32 total = above + bamboo_run(pos, -1) + 1;
    const auto top = [&] { return BlockPos{pos.x, pos.y + static_cast<i32>(above), pos.z}; };
    const auto grows = [&] {
        const BlockPos t = top();
        return total < kBambooHeight && bamboo_stage(state_for_client(t)) != 1 && open({t.x, t.y + 1, t.z});
    };
    if (!grows()) return false;
    const u32 more = 1 + random_int(2);
    for (u32 i = 0; i < more && grows(); ++i) {
        grow_bamboo(state_for_client(top()), top(), total);
        ++above;
        ++total;
    }
    return true;
}

// ---------------------------------------------------------------------------- mushrooms

// MushroomBlock.randomTick: one time in twenty-five, while few of it are near, it walks up to four steps through
// places where one could stand, and stands one where the fifth leads - if one can stand there.
void Game::tick_mushroom(BlockState state, BlockPos pos) {
    if (random_int(25) != 0 || !few_near(world::block_of(state), pos)) return;
    const BlockInfo& info = world::block_info_of(state);
    const auto next = [&](BlockPos from) {
        const i32 dx = static_cast<i32>(random_int(3)) - 1;
        const i32 up = static_cast<i32>(random_int(2)), down = static_cast<i32>(random_int(2));
        const i32 dz = static_cast<i32>(random_int(3)) - 1;
        return BlockPos{from.x + dx, from.y + up - down, from.z + dz};
    };
    const auto free = [&](BlockPos p) { return world::is_air(state_for_client(p)) && grower_survives(state, info, p); };
    BlockPos to = next(pos);
    for (u32 i = 0; i < 4; ++i) {
        if (free(to)) pos = to;
        to = next(pos);
    }
    if (free(to)) set_block(to, state, kUpdateClients);
}

// ---------------------------------------------------------------------------- the chorus

// ChorusPlantBlock.getStateWithConnections: an arm to every side that is its own kind or a flower, and down to end stone.
BlockState Game::chorus_plant_at(BlockPos pos) const {
    const BlockInfo& info = world::block_info_of(static_cast<BlockState>(gen::block::kChorusPlant));
    u32 arms = 0;
    for (u32 dir = 0; dir < 6; ++dir) {
        const BlockState beside = state_for_client(step(pos, dir));
        const u32 kind = world::block_info_of(beside).kind;
        if (kind == block_kind::kChorusPlant || kind == block_kind::kChorusFlower ||
            (dir == world::kDown && world::is(beside, world::tag::block::kSupportsChorusPlant)))
            arms |= kChorusArm[dir];
    }
    return static_cast<BlockState>(info.first_state + (kChorusAll - arms));
}

// ChorusFlowerBlock.randomTick: under air, the flower moves a block up and leaves its plant behind - always on
// end stone and over air, less likely the higher its stem; else it branches to the sides, a stage older, or
// dies; and at its fifth stage it is dead. Each new flower is heard (level events 1033, 1034).
void Game::tick_chorus_flower(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    const BlockPos above{pos.x, pos.y + 1, pos.z};
    const auto air = [&](BlockPos p) { return world::is_air(state_for_client(p)); };
    if (!air(above) || above.y > world_.max_y()) return;
    const u32 age = state - info.first_state;
    if (age >= kDeadAge) return;
    const auto plant = [](BlockState s) { return world::block_info_of(s).kind == block_kind::kChorusPlant; };
    const auto ground = [](BlockState s) { return (st::kGrow[s] & st::kSupportsChorus) != 0; };
    // allNeighborsEmpty: air on every side but the one it came from.
    const auto alone = [&](BlockPos p, u32 but) {
        for (const u32 dir : kHorizontal)
            if (dir != but && !air(step(p, dir))) return false;
        return true;
    };
    const auto flower = [&](BlockPos p, u32 at_age, u32 event) {  // placeGrownFlower / placeDeadFlower
        set_block(p, static_cast<BlockState>(info.first_state + at_age), kUpdateClients);
        level_event(event, p, 0);
    };
    bool up = false, on_ground = false;
    const BlockState under = state_for_client({pos.x, pos.y - 1, pos.z});
    if (ground(under)) {
        up = true;
    } else if (plant(under)) {
        u32 height = 1;
        for (u32 i = 0; i < 4; ++i) {
            const BlockState s = state_for_client({pos.x, pos.y - static_cast<i32>(height + 1), pos.z});
            if (!plant(s)) {
                on_ground = ground(s);
                break;
            }
            ++height;
        }
        if (height < 2 || height <= random_int(on_ground ? 5 : 4)) up = true;
    } else if (world::is_air(under)) {
        up = true;
    }
    if (up && alone(above, kNoSide) && air({pos.x, pos.y + 2, pos.z})) {
        set_block(pos, chorus_plant_at(pos), kUpdateClients);
        flower(above, age, 1033);
        return;
    }
    if (age >= 4) return flower(pos, kDeadAge, 1034);
    u32 tries = random_int(4);
    if (on_ground) ++tries;
    bool branched = false;
    for (u32 i = 0; i < tries; ++i) {
        const u32 dir = kHorizontal[random_int(4)];
        const BlockPos to = step(pos, dir);
        if (air(to) && air({to.x, to.y - 1, to.z}) && alone(to, world::opposite(dir))) {
            flower(to, age + 1, 1033);
            branched = true;
        }
    }
    if (branched)
        set_block(pos, chorus_plant_at(pos), kUpdateClients);
    else
        flower(pos, kDeadAge, 1034);
}

// ---------------------------------------------------------------------------- hands, and bone meal

// Whether cave vines have berries on them (CaveVines.hasGlowBerries: "state.hasProperty(BERRIES) && state.getValue(BERRIES)").
bool Game::has_glow_berries(BlockState state) {
    const BlockInfo& info = world::block_info_of(state);
    return (info.kind == block_kind::kGrowHead || info.kind == block_kind::kGrowBody) && Growing(info).has_berries(state);
}

// SweetBerryBushBlock.useWithoutItem, of a bush that has berries, and CaveVines.use, of vines that do: `who` - a player's hand,
// and of the vines a fox's mouth - picks them (the block's interact loot table, popped out of it), which is heard; the bush is at
// its second stage again, the vine bare.
void Game::pick_berries(BlockPos pos, BlockState state, u32 who) {
    const BlockInfo& info = world::block_info_of(state);
    const bool bush = info.kind == block_kind::kBerryBush;
    const u32 table = bush ? loot::kHarvestSweetBerryBush : loot::kHarvestCaveVine;
    const u32 sound = bush ? gen::sound::kBlockSweetBerryBushPickBerries : gen::sound::kBlockCaveVinesPickBerries;
    const BlockState picked = static_cast<BlockState>(bush ? info.first_state + 1 : state + 1);
    const entity::Handle picker = ents_.handle(who);
    std::vector<ItemStack> berries;
    block_drops(state, pos, ItemStack(), true, berries, table, nullptr, who);
    for (ItemStack& stack : berries) pop_resource(pos, std::move(stack));
    // "0.8F + random.nextFloat() * 0.4F", and of the vines Mth.randomBetween(random, 0.8F, 1.2F): the same float.
    play_sound(sound, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 0.8f + random_float() * 0.4f);
    set_block(pos, picked, kUpdateClients);
    game_event(events::kBlockChange, pos, ents_.resolve(picker), picked);
}

// useItemOn / useWithoutItem of a berry bush and of cave vines.
Game::Used Game::use_grower(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand) {
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind == block_kind::kBerryBush) {
        const u32 age = state - info.first_state;
        // SweetBerryBushBlock.useItemOn: bone meal on a bush that is not grown is the bone meal's business.
        if (age != 3 && held.item() == gen::item::kBoneMeal) return Used::kPass;
        if (age <= 1) return Used::kPass;
    } else if (!Growing(info).has_berries(state)) {
        return Used::kPass;
    }
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;  // (useWithoutItem: the main hand's alone)
    pick_berries(pos, state, pi);
    return Used::kSuccess;
}

// BoneMealItem.growCrop for the classes of this file: false where the block is no target now.
bool Game::meal_grower(BlockState state, const BlockInfo& info, BlockPos pos) {
    switch (info.kind) {
        case block_kind::kGrowHead:
        case block_kind::kGrowBody: return meal_growing(state, info, pos);
        case block_kind::kBerryBush:  // SweetBerryBushBlock: a stage
            if (state - info.first_state >= 3) return false;
            set_block(pos, static_cast<BlockState>(state + 1), kUpdateClients);
            return true;
        case block_kind::kCocoa:  // CocoaBlock: a stage
            if ((state - info.first_state) / props::cocoa::kAgeStride >= 2) return false;
            set_block(pos, static_cast<BlockState>(state + props::cocoa::kAgeStride), kUpdateClients);
            return true;
        case block_kind::kBambooSapling:
        case block_kind::kBamboo: return meal_bamboo(state, info, pos);
        case block_kind::kSapling:
        case block_kind::kPropagule:
        case block_kind::kLeaves: return meal_tree(state, info, pos);  // server/blocks/trees.cpp
        default:
            return meal_other(state, info,
                              pos);  // server/blocks/bone_meal.cpp - or not ported for it: gen_game.UNPORTED_BONEMEAL
    }
}

}  // namespace server
