// SPDX-License-Identifier: GPL-3.0-or-later
// An end gateway that knows no exit - one the fight has opened, one that was put there - and where it leads: the ground of an
// outer island a thousand blocks off, the way it lies from the middle of the end.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   TheEndGatewayBlockEntity (getPortalPosition, findOrCreateValidTeleportPos, findExitPortalXZPosTentative, isChunkEmpty,
//   findValidSpawnInChunk, findTallestBlock, spawnGatewayPortal, setExitPosition)
//
// In vanilla whoever goes through first waits with the whole server while the chunks out there are made. Here the search asks for
// them and goes on where it was with the next loop, and who goes through waits for it as for the other side of any portal of its
// own dimension (Game::arrive_here, place_locals: server/portals.cpp). One search a gateway: a second who comes through it
// meanwhile waits for the same, and whoever comes later finds the exit.
#include <cmath>

#include "base/log.hpp"
#include "server/game.hpp"
#include "worldgen/feature.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
using world::BlockState;

namespace {

constexpr double kTeleportDistance = 1024.0;  // teleportDistance
constexpr i32 kChunkLimit = 16;               // chunkLimit
constexpr i32 kAboveSurface = 10;             // GATEWAY_HEIGHT_ABOVE_SURFACE
constexpr i32 kLookAhead = 3;                 // (ours: so many chunks of the way are asked for at a time)

// BlockState.isCollisionShapeFullBlock (gen_physics: that is kShapeCube)
bool full_block(BlockState s) { return (gen::physics::kState[s] & gen::physics::kShapeMask) == gen::physics::kShapeCube; }

// LevelChunk.getHighestFilledSectionIndex: of the sections that hold anything but air, the highest; -1: none does.
i32 highest_filled(const world::Chunk& c) { return c.filled_sections ? 31 - std::countl_zero(c.filled_sections) : -1; }

}  // namespace

// findTallestBlock(level, around, dist, allowBedrock): of the columns within `dist` blocks - the middle one left out where
// bedrock does not count - the highest block that is whole; `around` where there is none.
BlockPos Game::tallest_block(BlockPos around, i32 dist, bool allow_bedrock) const {
    BlockPos tallest = around;
    bool any = false;
    for (i32 xd = -dist; xd <= dist; ++xd) {
        for (i32 zd = -dist; zd <= dist; ++zd) {
            if (xd == 0 && zd == 0 && !allow_bedrock) continue;
            for (i32 y = world_.max_y(); y > (any ? tallest.y : world_.min_y()); --y) {
                const BlockState s = world_.block(around.x + xd, y, around.z + zd);
                if (!full_block(s) || (!allow_bedrock && s == gen::block::kBedrock)) continue;
                tallest = {around.x + xd, y, around.z + zd};
                any = true;
                break;
            }
        }
    }
    return tallest;
}

// getPortalPosition, of a gateway in the end that has no exit: one is found - or made -, a gateway stands over it that leads
// back, and the first keeps where that is. False: it waits for chunks, and is asked again with the next loop. True: `exit`.
bool Game::find_gateway_exit(BlockPos entry, BlockPos& exit) {
    if (gateway_exit_portal(entry, exit)) return true;  // (whoever came before has had it found)
    GatewaySearch* s = nullptr;
    for (GatewaySearch& one : gateway_searches_)
        if (one.entry == entry) s = &one;
    if (!s) {
        s = &gateway_searches_.emplace_back();
        s->entry = entry;
        // findExitPortalXZPosTentative: "new Vec3(endGatewayPos.getX(), 0, endGatewayPos.getZ()).normalize()", a thousand and
        // twenty-four blocks that way. (Vec3.normalize: nothing for what is shorter than 1e-5.)
        const double x = entry.x, z = entry.z, length = std::sqrt(x * x + 0.0 * 0.0 + z * z);
        if (length >= 1.0E-5) s->way[0] = x / length, s->way[1] = z / length;
        s->at[0] = s->way[0] * kTeleportDistance, s->at[1] = s->way[1] * kTeleportDistance;
        s->left = kChunkLimit;
    }
    const auto chunk_at = [&](double x, double z, i32& cx, i32& cz) {  // getChunk(level, vec)
        cx = floor_int(x / 16.0), cz = floor_int(z / 16.0);
    };
    // Back towards the middle for as long as there is anything in the chunk, sixteen steps of a chunk's width at the most; then
    // out again for as long as there is nothing.
    i32 cx, cz;
    while (s->stage != GatewaySearch::kLook) {
        const bool back = s->stage == GatewaySearch::kBack;
        const double step = back ? -16.0 : 16.0;
        chunk_at(s->at[0], s->at[1], cx, cz);
        const world::Chunk* c = world_.find(cx, cz);
        if (!c) {
            for (i32 i = 0; i <= std::min(kLookAhead, s->left); ++i) {
                i32 x, z;
                chunk_at(s->at[0] + s->way[0] * step * i, s->at[1] + s->way[1] * step * i, x, z);
                if (!world_.find(x, z)) world_.request(x, z);
            }
            return false;
        }
        const bool empty = highest_filled(*c) == -1;  // isChunkEmpty
        if (back ? !empty && s->left-- > 0 : empty && s->left-- > 0) {
            s->at[0] = s->at[0] + s->way[0] * step, s->at[1] = s->at[1] + s->way[1] * step;
            continue;
        }
        s->stage = back ? GatewaySearch::kForward : GatewaySearch::kLook;
        s->left = kChunkLimit;
    }
    chunk_at(s->at[0], s->at[1], cx, cz);
    // What is looked at and built from here on is within a chunk of this one, all of which must tick; and who goes through comes
    // here (PLACE_PORTAL_TICKET), so it is held from now on.
    place_portal_ticket(cx, cz);
    if (!chunks_here(cx * 16 - 16, cz * 16 - 16, cx * 16 + 31, cz * 16 + 31, false, true)) return false;
    if (!s->has_ground) {
        const world::Chunk& c = *world_.find(cx, cz);
        s->has_ground = true;
        if (!valid_spawn_in_chunk(c, s->ground)) {
            // "BlockPos.containing(exitPortalXZPosTentative.x + 0.5, 75.0, exitPortalXZPosTentative.z + 0.5)": an island there.
            const BlockPos island{floor_int(s->at[0] + 0.5), 75, floor_int(s->at[1] + 0.5)};
            LOG_DEBUG("Failed to find a suitable block to teleport to, spawning an island on %d, %d, %d", island.x, island.y,
                      island.z);
            live_run(island, [&](worldgen::Decorator& decorator) {
                decorator.place_end_island_at(static_cast<i64>(pack_block_pos(island.x, island.y, island.z)),
                                              {island.x, island.y, island.z});
            });
            s->ground = island;
        } else {
            LOG_DEBUG("Found suitable block to teleport to: %d, %d, %d", s->ground.x, s->ground.y, s->ground.z);
        }
        s->ground = tallest_block(s->ground, 16, true);
        s->ground.y += kAboveSurface;
    }
    // (The tallest may stand at the edge of what is there: a gateway is three blocks wide, and its feature is lent nine chunks.)
    const BlockPos to = s->ground;
    if (!chunks_here(to.x - 16, to.z - 16, to.x + 16, to.z + 16, false) ||
        !chunks_here(to.x - 1, to.z - 1, to.x + 1, to.z + 1, false, true))
        return false;
    LOG_DEBUG("Creating portal at %d, %d, %d", to.x, to.y, to.z);
    const i32 back_to[3] = {entry.x, entry.y, entry.z};
    // spawnGatewayPortal(level, exitPortalPos, EndGatewayFeature.knownExit(portalEntryPos, false))
    live_run(to, [&](worldgen::Decorator& decorator) { decorator.place_end_gateway(back_to, false, {to.x, to.y, to.z}); });
    // setExitPosition(exitPortalPos, this.exactTeleport)
    if (Gateway* g = gateway_at(entry)) {
        g->exit = true;
        g->exit_portal[0] = to.x, g->exit_portal[1] = to.y, g->exit_portal[2] = to.z;
        gateway_changed(entry, true);
    }
    std::erase_if(gateway_searches_, [&](const GatewaySearch& one) { return one.entry == entry; });
    exit = to;
    return true;
}

// findValidSpawnInChunk: of the blocks of end stone from thirty up with nothing whole in the two over them, the one nearest to
// the middle of the world, at nought - a thousand blocks out that is the column nearest to it, and in that the lowest: across a
// chunk the squared distance changes by some 31 000, over thirty blocks of height by 2 700 -, the first of several as near (x
// first, then y, then z).
bool Game::valid_spawn_in_chunk(const world::Chunk& c, BlockPos& out) const {
    const i32 top = highest_filled(c);
    const i32 last = (top < 0 ? world_.min_y() : world_.min_y() + top * 16) + 16 - 1;  // getHighestSectionPosition() + 16 - 1
    bool any = false;
    double closest = 0.0;
    const i32 x0 = c.x * 16, z0 = c.z * 16;
    for (i32 z = z0; z < z0 + 16; ++z)
        for (i32 y = std::min(30, last); y <= std::max(30, last);
             ++y)  // (BlockPos.betweenClosed: from the lesser to the greater)
            for (i32 x = x0; x < x0 + 16; ++x) {
                if (world_.block(x, y, z) != gen::block::kEndStone || full_block(world_.block(x, y + 1, z)) ||
                    full_block(world_.block(x, y + 2, z)))
                    continue;
                const double dx = x + 0.5, dy = y + 0.5, dz = z + 0.5,
                             dist = dx * dx + dy * dy + dz * dz;  // distToCenterSqr(0, 0, 0)
                if (any && dist >= closest) continue;
                out = {x, y, z};
                closest = dist;
                any = true;
            }
    return any;
}

}  // namespace server
