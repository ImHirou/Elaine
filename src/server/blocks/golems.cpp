// SPDX-License-Identifier: GPL-3.0-or-later
// Golems out of blocks: a carved pumpkin or a jack o'lantern that comes to be on two blocks of
// snow is a snow golem, on a T of four blocks of iron an iron golem, on a block of copper (#copper)
// a copper golem - as green as that block, which is a chest of its copper from then on. And the wither: three skulls on a T of
// soul sand (WitherSkullBlock.checkSpawn).
//
// A dispenser puts the head on as well (the behaviours of a carved pumpkin and of a wither skeleton's skull).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   CarvedPumpkinBlock (onPlace, trySpawnGolem, canSpawnGolem, spawnGolemInWorld, clearPatternBlocks, updatePatternBlocks,
//   replaceCopperBlockWithChest, getWeatherStateFromPattern), CopperChestBlock (getFromCopperBlock: Game::copper_chest_at),
//   WitherSkullBlock (checkSpawn, canSpawnMob), and what those two items do in a dispenser (their DispenseBehaviors)
//   BlockPattern (find, matches, translateAndRotate) - the patterns are that class's own, and so
//   they are code here: one aisle each, rows from the top.
//
// A pattern is looked for as vanilla looks: from the pumpkin and the 26 places beyond it, turned
// every way a pattern can be turned - a golem may be built lying down, or on its head - and the
// first that fits is taken, which decides where the golem stands.
#include <algorithm>

#include "server/game.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP

namespace server {

using namespace proto;
using world::BlockState;

namespace {

struct Pattern {
    i32 width, height;
    const char* cells;    // rows from the top: ^ the pumpkin, # the body, ~ air, anything else whatever is there
    BlockState body;      // the block of #...
    u8 body_tag;          // ...or, if this is not 0, the bit of state::kGrow a state of it has
    bool wither = false;  // ^ is a wither skeleton's skull, standing or on a wall, and # is #wither_summon_base_blocks
};
constexpr Pattern kSnowGolem{1, 3, "^##", static_cast<BlockState>(gen::block::kSnowBlock), 0};
constexpr Pattern kIronGolem{3, 3, "~^~###~#~", static_cast<BlockState>(gen::block::kIronBlock), 0};
constexpr Pattern kCopperGolem{1, 2, "^#", 0, world::state::kCopperTag};
// WitherSkullBlock.getOrCreateWitherFull: "^^^", "###", "~#~".
constexpr Pattern kWither{3, 3, "^^^###~#~", 0, 0, true};
// ...and each of them but for its head (getOrCreateSnowGolemBase, ..IronGolemBase, ..CopperGolemBase, ..WitherBase), which a
// dispenser looks for before it puts that on: there anything may be, and in the whole of a wither's upper row.
constexpr Pattern kSnowGolemBase{1, 3, " ##", static_cast<BlockState>(gen::block::kSnowBlock), 0};
constexpr Pattern kIronGolemBase{3, 3, "~ ~###~#~", static_cast<BlockState>(gen::block::kIronBlock), 0};
constexpr Pattern kCopperGolemBase{1, 2, " #", 0, world::state::kCopperTag};
constexpr Pattern kWitherBase{3, 3, "   ###~#~", 0, 0, true};

struct Match {
    BlockPos corner;
    u32 forwards, up;
};

// Direction.getUnitVec3i, in the order of Direction.values().
constexpr i32 kNormal[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};

// BlockPattern.translateAndRotate: the place of a pattern's cell, `right` along its rows and `down` them.
BlockPos cell(const Match& m, i32 right, i32 down) {
    const i32 *f = kNormal[m.forwards], *u = kNormal[m.up];
    const i32 r[3] = {f[1] * u[2] - f[2] * u[1], f[2] * u[0] - f[0] * u[2], f[0] * u[1] - f[1] * u[0]};  // forwards x up
    return {m.corner.x + u[0] * -down + r[0] * right, m.corner.y + u[1] * -down + r[1] * right,
            m.corner.z + u[2] * -down + r[2] * right};
}

bool fits(const Pattern& p, char c, BlockState state) {
    switch (c) {
        case '^':  // "state.is(Blocks.CARVED_PUMPKIN) || state.is(Blocks.JACK_O_LANTERN)"
            if (p.wither)
                return world::block_of(state) == world::block_of(static_cast<BlockState>(gen::block::kWitherSkeletonSkull)) ||
                       world::block_of(state) == world::block_of(static_cast<BlockState>(gen::block::kWitherSkeletonWallSkull));
            return world::block_of(state) == world::block_of(static_cast<BlockState>(gen::block::kCarvedPumpkin)) ||
                   world::block_of(state) == world::block_of(static_cast<BlockState>(gen::block::kJackOLantern));
        case '#':
            if (p.wither) return world::is(state, gen::attached::kWitherBase);
            return p.body_tag ? (world::state::kGrow[state] & p.body_tag) != 0
                              : world::block_of(state) == world::block_of(p.body);
        case '~': return world::is_air(state);
        default: return true;
    }
}

// BlockPattern.find: every place from `at` to as far beyond it as the pattern is long, x first,
// then y, then z; at each, every way to turn the pattern, in the order of Direction.values().
template <class StateAt>
bool find(const Pattern& p, BlockPos at, const StateAt& state_at, Match& m) {
    const i32 reach = std::max(p.width, p.height);
    for (i32 z = 0; z < reach; ++z)
        for (i32 y = 0; y < reach; ++y)
            for (i32 x = 0; x < reach; ++x)
                for (u32 forwards = 0; forwards < 6; ++forwards)
                    for (u32 up = 0; up < 6; ++up) {
                        if (up == forwards || up == world::opposite(forwards)) continue;
                        m = {{at.x + x, at.y + y, at.z + z}, forwards, up};
                        bool all = true;
                        for (i32 right = 0; all && right < p.width; ++right)
                            for (i32 down = 0; all && down < p.height; ++down)
                                all = fits(p, p.cells[down * p.width + right], state_at(cell(m, right, down)));
                        if (all) return true;
                    }
    return false;
}

}  // namespace

// CarvedPumpkinBlock.trySpawnGolem, from its onPlace: the snow golem first, then the one of iron,
// then the one of copper - which stands where the pumpkin was, over a chest.
void Game::try_spawn_golem(BlockPos pos) {
    const auto state_at = [&](BlockPos p) { return state_for_client(p); };
    Match m;
    u32 made = kNone;  // the golem's slot
    const auto make = [&](const Pattern& p, u32 type, i32 right, i32 down) {
        if (!find(p, pos, state_at, m)) return false;
        if (ents_.full()) return true;  // (no room for one more: the blocks stay)
        // spawnGolemInWorld: the blocks go, each seen to break (clearPatternBlocks); the golem stands in the
        // middle of the cell named, a twentieth of a block up; then what was around the blocks is told.
        for (i32 x = 0; x < p.width; ++x)
            for (i32 y = 0; y < p.height; ++y) {
                const BlockPos at = cell(m, x, y);
                const BlockState was = state_for_client(at);
                set_block(at, world::kAir, kUpdateClients);
                level_event(kLevelEventDestroyBlock, at, was);
            }
        const BlockPos feet = cell(m, right, down);
        made = summon(type, feet.x + 0.5, feet.y + 0.05, feet.z + 0.5, 0.0f);
        // trySpawnGolem: "ironGolem.setPlayerCreated(true)" - before it is in the world: what it is shown as first.
        if (type == gen::entity_type::kIronGolem && made != kNone && ents_.by_slot(made) != kNone)
            set_player_created(ents_.by_slot(made), true);
        // "level.getEntitiesOfClass(ServerPlayer.class, golem.getBoundingBox().inflate(5.0))"
        if (const u32 row = made == kNone ? kNone : ents_.by_slot(made); row != kNone)
            players_in(world::inflated(box_of(row), 5.0, 5.0, 5.0), [&](u32 pi) { Criteria::summoned_entity(*this, pi, row); });
        for (i32 x = 0; x < p.width; ++x)
            for (i32 y = 0; y < p.height; ++y) update_neighbors_at(cell(m, x, y), world::block_of(world::kAir));
        return true;
    };
    if (make(kSnowGolem, gen::entity_type::kSnowGolem, 0, 2)) return;
    if (make(kIronGolem, gen::entity_type::kIronGolem, 1, 2)) return;
    // (What the two blocks were is asked before they are gone: BlockInWorld.getState keeps it.)
    if (!find(kCopperGolem, pos, state_at, m)) return;
    const BlockPos body = cell(m, 0, 1);
    const BlockState copper = state_at(body), head = state_at(cell(m, 0, 0));
    if (!make(kCopperGolem, gen::entity_type::kCopperGolem, 0, 0) || made == kNone) return;
    // replaceCopperBlockWithChest: a chest of the same copper, turned as the pumpkin was; beside another, half of a pair. Of what
    // else is of #copper a plain one ("getOrDefault(copperBlock, Blocks.COPPER_CHEST.weathering().unaffected())").
    const u32 of = world::block_of(copper);
    u32 chest = world::block_of(static_cast<BlockState>(gen::block::kCopperChest));
    for (const auto& built : gen::mobs::copper_golem::kBuilt)
        if (built.copper == of) chest = built.chest;
    const u32 facing = world::kNorth + (head - world::block_info_of(head).first_state);  // `facing` is all a pumpkin has
    set_block(body, copper_chest_at(world::block_info(chest), facing, body), kUpdateClients);
    // "copperGolem.spawn(getWeatherStateFromPattern(match))"
    if (const u32 row = ents_.by_slot(made); row != kNone) golem_built(row, world::weathered(of));
}

// WitherSkullBlock.checkSpawn, from its setPlacedBy: a wither skeleton's skull that is the third on a T of soul
// sand is a wither - where the game is not peaceful. The blocks go as a golem's do, and the wither stands in
// the middle of the T's foot, a little over half a block up, turned along the T, and gathers its strength.
void Game::try_spawn_wither(BlockPos pos) {
    const BlockState placed = state_for_client(pos);
    if (world::block_of(placed) != world::block_of(static_cast<BlockState>(gen::block::kWitherSkeletonSkull)) &&
        world::block_of(placed) != world::block_of(static_cast<BlockState>(gen::block::kWitherSkeletonWallSkull)))
        return;
    if (pos.y < world_.min_y() || difficulty_ == Difficulty::kPeaceful) return;
    Match m;
    if (!find(kWither, pos, [&](BlockPos p) { return state_for_client(p); }, m)) return;
    if (ents_.full()) return;
    for (i32 x = 0; x < kWither.width; ++x)
        for (i32 y = 0; y < kWither.height; ++y) {
            const BlockPos at = cell(m, x, y);
            const BlockState was = state_for_client(at);
            set_block(at, world::kAir, kUpdateClients);
            level_event(kLevelEventDestroyBlock, at, was);
        }
    const BlockPos feet = cell(m, 1, 2);
    // "match.getForwards().getAxis() == Direction.Axis.X ? 0.0f : 90.0f"
    const float yaw = m.forwards == world::kWest || m.forwards == world::kEast ? 0.0f : 90.0f;
    const u32 slot = summon(gen::entity_type::kWither, feet.x + 0.5, feet.y + 0.55, feet.z + 0.5, yaw);
    if (const u32 row = slot == entity::kNone ? slot : ents_.by_slot(slot); row != entity::kNone) {
        make_invulnerable(row);
        // (Vanilla says so before it is in the level: nobody can tell.)
        players_in(world::inflated(box_of(row), 50.0, 50.0, 50.0), [&](u32 pi) { Criteria::summoned_entity(*this, pi, row); });
    }
    for (i32 x = 0; x < kWither.width; ++x)
        for (i32 y = 0; y < kWither.height; ++y) update_neighbors_at(cell(m, x, y), world::block_of(world::kAir));
}

// What a dispenser does with a carved pumpkin and with a wither skeleton's skull, first of all: where the block `at` before it is
// air ("level.isEmptyBlock(target)") and there is a golem or a wither without its head about it - looked for from `at` as the
// whole one is -, the head is put there. That the whole of it is there then is not asked: vanilla finds a base that needs its
// head elsewhere, too, and the head stands by. False: there is none, and nothing was put anywhere.
//
// SpawnGolemFromCarvedPumpkinDispenseBehavior: CarvedPumpkinBlock.canSpawnGolem; its onPlace makes the golem (Game::on_place).
bool Game::dispense_golem_head(BlockPos at) {
    const auto state_at = [&](BlockPos p) { return state_for_client(p); };
    Match m;
    if (!world::is_air(state_at(at)) || (!find(kSnowGolemBase, at, state_at, m) && !find(kIronGolemBase, at, state_at, m) &&
                                         !find(kCopperGolemBase, at, state_at, m)))
        return false;
    set_block(at, static_cast<BlockState>(gen::block::kCarvedPumpkin));
    game_event(events::kBlockPlace, at);
    return true;
}

// SpawnWitherFromWitherSkeletonSkullDispenseBehavior: WitherSkullBlock.canSpawnMob - of that skull alone ("itemStack.is(..)"),
// not in the two lowest layers, where the whole one asks for the lowest alone.
bool Game::dispense_wither_head(BlockPos at, u32 facing, u32 item) {
    const auto state_at = [&](BlockPos p) { return state_for_client(p); };
    Match m;
    if (item != gen::item::kWitherSkeletonSkull || !world::is_air(state_at(at)) || at.y < world_.min_y() + 2 ||
        difficulty_ == Difficulty::kPeaceful || !find(kWitherBase, at, state_at, m))
        return false;
    // "setValue(SkullBlock.ROTATION, RotationSegment.convertToSegment(direction))": a quarter is four of its sixteen, from the
    // south on (Direction.get2DDataValue); up and down are none.
    static constexpr u8 kSegment[6] = {0, 0, 8, 0, 4, 12};
    set_block(at,
              static_cast<BlockState>(gen::block::kWitherSkeletonSkull + kSegment[facing] * gen::props::skull::kRotationStride));
    game_event(events::kBlockPlace, at);
    try_spawn_wither(at);
    return true;
}

}  // namespace server
