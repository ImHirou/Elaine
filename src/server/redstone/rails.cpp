// SPDX-License-Identifier: GPL-3.0-or-later
// Rails. A port of BaseRailBlock, RailBlock, PoweredRailBlock (the activator rail is one), DetectorRailBlock and
// RailState (26.3).
//
// A rail takes the shape that joins it to the rails around it, and makes them join it: RailState, which is
// written as vanilla has it - the order it asks its neighbours in, the list of connections it keeps and what it
// writes to the world between two questions are what a junction's shape comes of. A curve at a junction of three
// turns with a signal. A powered rail is on while a signal reaches it, by itself or along at most eight more of
// its kind that are on (findPoweredRailSignal). A detector rail is pressed by a cart (Game::cart_on_rail,
// server/entities/minecarts.cpp), looks again every second for as long as one is there, and a comparator reads what that carries.
#include "server/game.hpp"
#include "server/redstone/redstone.hpp"
#include "world/rail.hpp"

namespace server {

using namespace proto;
using namespace redstone;
using world::BlockInfo;
using world::BlockState;
namespace st = world::state;

namespace {

using namespace world::rail;  // the shapes, is_rail, shape_of, is_slope
namespace rail = props::rail;
namespace prail = props::powered_rail;

BlockState with_shape(BlockState s, const BlockInfo& info, u32 shape) {
    return static_cast<BlockState>(s + (static_cast<i32>(shape) - static_cast<i32>(shape_of(s, info))) *
                                           static_cast<i32>(rail::kShapeStride));
}
BlockState rail_with_powered(BlockState s, const BlockInfo& info, bool powered) {
    return static_cast<BlockState>(info.first_state + (powered ? 0 : 1) * prail::kPoweredStride +
                                   (s - info.first_state) % prail::kPoweredStride);
}

BlockPos north(BlockPos p) { return {p.x, p.y, p.z - 1}; }
BlockPos south(BlockPos p) { return {p.x, p.y, p.z + 1}; }
BlockPos west(BlockPos p) { return {p.x - 1, p.y, p.z}; }
BlockPos east(BlockPos p) { return {p.x + 1, p.y, p.z}; }
BlockPos above(BlockPos p) { return {p.x, p.y + 1, p.z}; }
BlockPos below(BlockPos p) { return {p.x, p.y - 1, p.z}; }

}  // namespace

// RailState: a rail, and the places it is joined to.
struct RailState {
    Game& g;
    BlockPos pos;
    BlockState state;
    const BlockInfo* info;
    bool straight;
    BlockPos connections[4];  // (two of its shape, and one that connectTo adds before the shape is made anew)
    u32 count = 0;

    RailState(Game& game, BlockPos at, BlockState s)
        : g(game), pos(at), state(s), info(&world::block_info_of(s)), straight(is_straight(world::block_info_of(s))) {
        update_connections(shape_of(s, *info));
    }

    bool rail_at(BlockPos p) const { return is_rail(g.world_.block(p.x, p.y, p.z)); }

    void update_connections(u32 shape) {
        count = 2;
        switch (shape) {
            case kNorthSouth: connections[0] = north(pos), connections[1] = south(pos); break;
            case kEastWest: connections[0] = west(pos), connections[1] = east(pos); break;
            case kAscEast: connections[0] = west(pos), connections[1] = above(east(pos)); break;
            case kAscWest: connections[0] = above(west(pos)), connections[1] = east(pos); break;
            case kAscNorth: connections[0] = above(north(pos)), connections[1] = south(pos); break;
            case kAscSouth: connections[0] = north(pos), connections[1] = above(south(pos)); break;
            case kSouthEast: connections[0] = east(pos), connections[1] = south(pos); break;
            case kSouthWest: connections[0] = west(pos), connections[1] = south(pos); break;
            case kNorthWest: connections[0] = west(pos), connections[1] = north(pos); break;
            default: connections[0] = east(pos), connections[1] = north(pos); break;  // NORTH_EAST
        }
    }

    // getRail: the rail there, one above, or one below.
    bool find_rail(BlockPos p, BlockPos& at, BlockState& s) const {
        for (const BlockPos test : {p, above(p), below(p)}) {
            s = g.world_.block(test.x, test.y, test.z);
            if (is_rail(s)) {
                at = test;
                return true;
            }
        }
        return false;
    }
    bool has_rail(BlockPos p) const { return rail_at(p) || rail_at(above(p)) || rail_at(below(p)); }

    bool has_connection(BlockPos p) const {
        for (u32 i = 0; i < count; ++i)
            if (connections[i].x == p.x && connections[i].z == p.z) return true;
        return false;
    }
    bool connects_to(const RailState& other) const { return has_connection(other.pos); }
    bool can_connect_to(const RailState& other) const { return connects_to(other) || count != 2; }

    // removeSoftConnections: what it points at and is no rail that points back is no connection.
    void remove_soft_connections() {
        for (u32 i = 0; i < count; ++i) {
            BlockPos at;
            BlockState s;
            if (find_rail(connections[i], at, s) && RailState(g, at, s).connects_to(*this)) {
                connections[i] = at;
                continue;
            }
            for (u32 k = i; k + 1 < count; ++k) connections[k] = connections[k + 1];
            --count;
            --i;
        }
    }

    u32 count_potential_connections() const {
        u32 n = 0;
        for (const u32 dir : kHorizontal) n += has_rail(step(pos, dir));
        return n;
    }

    bool has_neighbor_rail(BlockPos p) const {
        BlockPos at;
        BlockState s;
        if (!find_rail(p, at, s)) return false;
        RailState neighbor(g, at, s);
        neighbor.remove_soft_connections();
        return neighbor.can_connect_to(*this);
    }

    // The slopes of a straight shape: up to the rail that lies a step higher at one of its ends.
    u32 sloped(u32 shape) const {
        if (shape == kNorthSouth) {
            if (rail_at(above(north(pos)))) shape = kAscNorth;
            if (rail_at(above(south(pos)))) shape = kAscSouth;
        }
        if (shape == kEastWest) {
            if (rail_at(above(east(pos)))) shape = kAscEast;
            if (rail_at(above(west(pos)))) shape = kAscWest;
        }
        return shape;
    }

    static constexpr u32 kNoShape = 0xFF;

    // connectTo: a rail that was placed beside it joins it - it turns to that one.
    void connect_to(const RailState& other) {
        connections[count++] = other.pos;
        const bool n = has_connection(north(pos)), s = has_connection(south(pos)), w = has_connection(west(pos)),
                   e = has_connection(east(pos));
        u32 shape = kNoShape;
        if (n || s) shape = kNorthSouth;
        if (w || e) shape = kEastWest;
        if (!straight) {
            if (s && e && !n && !w) shape = kSouthEast;
            if (s && w && !n && !e) shape = kSouthWest;
            if (n && w && !s && !e) shape = kNorthWest;
            if (n && e && !s && !w) shape = kNorthEast;
        }
        shape = sloped(shape);
        if (shape == kNoShape) shape = kNorthSouth;
        state = with_shape(state, *info, shape);
        g.set_block(pos, state, Game::kUpdateAll);
    }

    // place: the shape that joins it to the rails around it - and they are told to join it.
    void place(bool has_signal, bool first, u32 default_shape) {
        const bool n = has_neighbor_rail(north(pos)), s = has_neighbor_rail(south(pos)), w = has_neighbor_rail(west(pos)),
                   e = has_neighbor_rail(east(pos));
        u32 shape = kNoShape;
        const bool north_or_south = n || s, west_or_east = w || e;
        if (north_or_south && !west_or_east) shape = kNorthSouth;
        if (west_or_east && !north_or_south) shape = kEastWest;
        const bool south_and_east = s && e, south_and_west = s && w, north_and_east = n && e, north_and_west = n && w;
        if (!straight) {
            if (south_and_east && !n && !w) shape = kSouthEast;
            if (south_and_west && !n && !e) shape = kSouthWest;
            if (north_and_west && !s && !e) shape = kNorthWest;
            if (north_and_east && !s && !w) shape = kNorthEast;
        }
        if (shape == kNoShape) {
            if (north_or_south && west_or_east)
                shape = default_shape;
            else if (north_or_south)
                shape = kNorthSouth;
            else if (west_or_east)
                shape = kEastWest;
            if (!straight) {
                // (The last that holds wins: a signal turns the curve of a junction the other way round.)
                if (has_signal) {
                    if (south_and_east) shape = kSouthEast;
                    if (south_and_west) shape = kSouthWest;
                    if (north_and_east) shape = kNorthEast;
                    if (north_and_west) shape = kNorthWest;
                } else {
                    if (north_and_west) shape = kNorthWest;
                    if (north_and_east) shape = kNorthEast;
                    if (south_and_west) shape = kSouthWest;
                    if (south_and_east) shape = kSouthEast;
                }
            }
        }
        shape = sloped(shape);
        if (shape == kNoShape) shape = default_shape;
        update_connections(shape);
        state = with_shape(state, *info, shape);
        if (!first && g.world_.block(pos.x, pos.y, pos.z) == state) return;
        g.set_block(pos, state, Game::kUpdateAll);
        for (u32 i = 0; i < count; ++i) {
            BlockPos at;
            BlockState there;
            if (!find_rail(connections[i], at, there)) continue;
            RailState neighbor(g, at, there);
            neighbor.remove_soft_connections();
            if (neighbor.can_connect_to(*this)) neighbor.connect_to(*this);
        }
    }
};

// BaseRailBlock.updateDir
BlockState Game::rail_update_dir(BlockState state, BlockPos pos, bool first) {
    RailState rail(*this, pos, state);
    rail.place(has_neighbour_signal(pos), first, shape_of(state, *rail.info));
    return rail.state;
}

// BaseRailBlock.getStateForPlacement: along the way its placer looks, wet in a source of water.
BlockState Game::rail_for_placement(u32 pi, const BlockInfo& block, BlockPos at) const {
    const u32 facing = horizontal_direction(ents_.yaw[pi]);
    const u32 shape = facing == world::kEast || facing == world::kWest ? kEastWest : kNorthSouth;
    const u32 dry = world::holds_water_source(state_for_client(at)) ? 0 : 1;
    // (The default state: dry, and a rail that carries a signal without one.)
    return static_cast<BlockState>(with_shape(block.default_state, block, shape) - (dry ? 0 : 1));
}

// BaseRailBlock.onPlace (DetectorRailBlock's looks what presses it as well): its shape - and a rail that carries
// a signal looks for one (updateState(state, level, pos, movedByPiston): Level.neighborChanged with the state it has now).
void Game::rail_placed(BlockState state, const BlockInfo& info, BlockPos pos, BlockState old) {
    const bool moved = placing_moved_;
    if (world::block_of(old) == world::block_of(state)) return;
    state = rail_update_dir(state, pos, true);
    if (is_straight(info))
        add_update({NeighborUpdate::kFull, kNoSide, 0, moved, state, static_cast<u16>(world::block_of(state)), pos, {}, 0, 0});
    if (info.kind == block_kind::kDetectorRail) detector_rail_check(pos, state);
}

// BaseRailBlock.neighborChanged: gone with what it lies on - or, a slope, with what it leans on; otherwise the
// class's own updateState.
void Game::rail_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos, u32 source_block) {
    if (world::block_of(world_.block(pos.x, pos.y, pos.z)) != world::block_of(state)) return;
    const u32 shape = shape_of(state, info);
    const auto rigid = [&](BlockPos p) { return supports_rigid(p); };
    const bool gone = !rigid(below(pos)) || (shape == kAscEast && !rigid(east(pos))) ||
                      (shape == kAscWest && !rigid(west(pos))) || (shape == kAscNorth && !rigid(north(pos))) ||
                      (shape == kAscSouth && !rigid(south(pos)));
    if (gone) {
        const bool moved = told_moved_;
        drop_resources(state, pos);
        set_block(pos, static_cast<BlockState>(st::fluid_legacy_of(world_.block(pos.x, pos.y, pos.z))),
                  kUpdateAll | (moved ? kUpdateMoveByPiston : 0));
        return;
    }
    switch (info.kind) {
        case block_kind::kRail:  // RailBlock.updateState: at a junction of three, a source of signals beside it turns it
            if ((st::kRedstone[world::block_info(source_block).default_state] & st::kSignalSource) &&
                RailState(*this, pos, state).count_potential_connections() == 3)
                rail_update_dir(state, pos, false);
            break;
        case block_kind::kPoweredRail: {  // PoweredRailBlock.updateState
            const bool should =
                has_neighbour_signal(pos) || rail_find_power(pos, state, true, 0) || rail_find_power(pos, state, false, 0);
            if (should == world::rail::powered(state, info)) break;
            const u32 block = world::block_of(state);
            set_block(pos, rail_with_powered(state, info, should), kUpdateAll);
            update_neighbors_at(below(pos), block);
            if (is_slope(shape)) update_neighbors_at(above(pos), block);
            break;
        }
        default: break;  // (DetectorRailBlock has none)
    }
}

// PoweredRailBlock.findPoweredRailSignal: along the rail, one way - the next of its kind that lies as this one
// does and is on has a signal, or the one after it has.
bool Game::rail_find_power(BlockPos pos, BlockState state, bool forward, u32 depth) const {
    if (depth >= 8) return false;
    const BlockInfo& info = world::block_info_of(state);
    i32 x = pos.x, y = pos.y, z = pos.z;
    bool check_below = true;
    u32 shape = shape_of(state, info);
    switch (shape) {
        case kNorthSouth: z += forward ? 1 : -1; break;
        case kEastWest: x += forward ? -1 : 1; break;
        case kAscEast:
            if (forward) {
                --x;
            } else {
                ++x, ++y, check_below = false;
            }
            shape = kEastWest;
            break;
        case kAscWest:
            if (forward) {
                --x, ++y, check_below = false;
            } else {
                ++x;
            }
            shape = kEastWest;
            break;
        case kAscNorth:
            if (forward) {
                ++z;
            } else {
                --z, ++y, check_below = false;
            }
            shape = kNorthSouth;
            break;
        case kAscSouth:
            if (forward) {
                ++z, ++y, check_below = false;
            } else {
                --z;
            }
            shape = kNorthSouth;
            break;
        default: break;
    }
    // isSameRailWithPower
    const auto same = [&](BlockPos at) {
        const BlockState s = world_.block(at.x, at.y, at.z);
        if (world::block_of(s) != world::block_of(state)) return false;
        const u32 mine = shape_of(s, info);
        if (shape == kEastWest && (mine == kNorthSouth || mine == kAscNorth || mine == kAscSouth)) return false;
        if (shape == kNorthSouth && (mine == kEastWest || mine == kAscEast || mine == kAscWest)) return false;
        if (!world::rail::powered(s, info)) return false;
        return has_neighbour_signal(at) || rail_find_power(at, s, forward, depth + 1);
    };
    return same({x, y, z}) || (check_below && same({x, y - 1, z}));
}

// DetectorRailBlock.checkPressed: down with a cart on it, up without one - the rails it joins are told of either
// (updatePowerToConnected), and its neighbours, and those of the block it lies on -, and while one is there it looks again in
// twenty ticks. What reads it hears of it each time: what the cart carries may be another by now.
void Game::detector_rail_check(BlockPos pos, BlockState state) {
    const BlockInfo& info = world::block_info_of(state);
    if (!supports_rigid(below(pos))) return;
    if (world::block_of(world_.block(pos.x, pos.y, pos.z)) != world::block_of(state)) return;
    const u32 block = world::block_of(state);
    const bool was = world::rail::powered(state, info), should = cart_on_rail(pos, CartKind::kAny) != kNone;
    if (was != should) {
        const BlockState now = rail_with_powered(state, info, should);
        set_block(pos, now, kUpdateAll);
        const RailState rail(*this, pos, now);
        for (u32 i = 0; i < rail.count; ++i) {
            const BlockPos at = rail.connections[i];
            const BlockState there = world_.block(at.x, at.y, at.z);
            add_update({NeighborUpdate::kFull, kNoSide, 0, false, there, static_cast<u16>(world::block_of(there)), at, {}, 0, 0});
        }
        update_neighbors_at(pos, block);
        update_neighbors_at(below(pos), block);
    }
    if (should) schedule_tick(pos, state, 20);  // PRESSED_CHECK_PERIOD
    update_neighbour_for_output_signal(pos, block);
}

// DetectorRailBlock.entityInside: one that is up looks. (Whoever is in it, in vanilla: here a cart alone, for nobody else changes
// what is found.)
void Game::detector_rail_entity_inside(u32 row, BlockState state, const BlockInfo& info, BlockPos pos) {
    if (entity::is_cart(ents_.type[row]) && !world::rail::powered(state, info)) detector_rail_check(pos, state);
}

// DetectorRailBlock.getAnalogOutputSignal, of one that is down: the successes of a command block's cart; else how full the first
// is that holds anything.
i32 Game::detector_rail_output(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (!world::rail::powered(state, info)) return 0;
    if (const u32 row = cart_on_rail(pos, CartKind::kCommand); row != kNone) return cart_successes(ents_.slot[row]);
    const u32 row = cart_on_rail(pos, CartKind::kHolds);
    if (row == kNone) return 0;
    const u32 slot = ents_.slot[row];
    unpack_hold(slot);
    const Hold* hold = holds_.find(slot);
    if (!hold || hold->size == 0) return 0;
    const ItemStack* const items = hold->items;
    return static_cast<i32>(container_signal(&items, 1, hold->size));
}

// BaseRailBlock.affectNeighborsAfterRemoval: what a slope leaned towards, and what a rail that carries a signal
// may have powered.
void Game::rail_removed(BlockState old, const BlockInfo& info, BlockPos pos, bool moved) {
    if (moved) return;
    const u32 block = world::block_of(old);
    if (is_slope(shape_of(old, info))) update_neighbors_at(above(pos), block);
    if (is_straight(info)) {
        update_neighbors_at(pos, block);
        update_neighbors_at(below(pos), block);
    }
}

// DetectorRailBlock.tick: one that is down looks what presses it.
void Game::tick_detector_rail(BlockState state, const BlockInfo& info, BlockPos pos) {
    if (world::rail::powered(state, info)) detector_rail_check(pos, state);
}

}  // namespace server
