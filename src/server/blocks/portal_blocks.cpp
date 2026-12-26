// SPDX-License-Identifier: GPL-3.0-or-later
// The portals as blocks: a nether portal - lit by a fire in a frame of obsidian, gone when its frame is no longer
// whole - the end portal that twelve eyes in their frames make, and the end gateway's block entity. What happens to
// whoever is in one of them is server/portals.cpp's: each block's entityInside ends in Game::set_inside_portal.
//
// From the 26.3 jar, each function names the method it follows:
//   PortalShape (findEmptyPortalShape, findPortalShape, findAnyShape, calculateBottomLeft, calculateWidth,
//   getDistanceUntilEdgeAboveFrame, calculateHeight, hasTopFrame, getDistanceUntilTop, isEmpty, isValid, isComplete,
//   createPortalBlocks), BaseFireBlock (onPlace's portal, inPortalDimension, isPortal), NetherPortalBlock
//   (updateShape, entityInside, randomTick), EnderEyeItem.useOn, EndPortalFrameBlock.getOrCreatePortalShape, BlockPattern (find,
//   matches, translateAndRotate), Block.pushEntitiesUp, ServerLevel.globalLevelEvent, EndPortalBlock.entityInside,
//   EndGatewayBlock.entityInside, TheEndGatewayBlockEntity (loadAdditional, saveAdditional, getUpdateTag, portalTick,
//   isSpawning, isCoolingDown, triggerCooldown, triggerEvent).
//
// What is NOT here:
//   * Entity.canUsePortal, setAsInsidePortal and everything after it - and the end portal's credits for a player
//     who has not seen them: server/portals.cpp;
//   * a gateway's getPortalDestination, findExitPosition, findOrCreateValidTeleportPos: server/portals.cpp, which
//     asks the gateway what it keeps (gateway_exit_portal, gateway_exact_teleport) and starts its cooldown;
//   * EnderEyeItem.use - an eye thrown to a stronghold (EyeOfEnder): server/entities/ender_eyes.cpp;
//   * ServerLevel.globalLevelEvent to the players of the other dimensions (each is told the event at where it
//     stands): only this game's players are told - that would be mail, server/portals.cpp's to send.
#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "server/dimensions.hpp"
#include "server/game.hpp"
#include "server/mobs/spawning.hpp"
#include "server/records/criteria.hpp"
#include "server/save/tag_values.hpp"
#include "world/shapes.hpp"

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;

namespace {

constexpr u32 kLevelEventEndPortalFrameFill = 1503;  // LevelEvent.END_PORTAL_FRAME_FILL
constexpr u32 kLevelEventEndPortalSpawn = 1038;      // LevelEvent.SOUND_END_PORTAL_SPAWN
constexpr u8 kEventCooldown = 1;                     // TheEndGatewayBlockEntity.EVENT_COOLDOWN
constexpr i32 kGatewaySpawnTime = 200;               // SPAWN_TIME
constexpr i32 kGatewayCooldownTime = 40;             // COOLDOWN_TIME
constexpr i64 kGatewayAttentionInterval = 2400;      // ATTENTION_INTERVAL

BlockPos step(BlockPos p, u32 dir, i32 n = 1) {
    return {p.x + world::kStepX[dir] * n, p.y + world::kStepY[dir] * n, p.z + world::kStepZ[dir] * n};
}

// PortalShape.FRAME: "state.is(BlockTags.NETHER_PORTAL_FRAME)" - obsidian (gen.py holds the tag to it).
bool frame(BlockState s) { return world::block_of(s) == world::block_of(static_cast<BlockState>(gen::block::kObsidian)); }
// PortalShape.isEmpty: "state.isAir() || state.is(BlockTags.FIRE) || state.is(Blocks.NETHER_PORTAL)" (#fire is fire and
// soul fire: gen.py).
bool empty(BlockState s) {
    const u32 kind = world::block_info_of(s).kind;
    return world::is_air(s) || kind == block_kind::kFire || kind == block_kind::kSoulFire || kind == block_kind::kNetherPortal;
}
bool nether_portal(BlockState s) { return world::block_info_of(s).kind == block_kind::kNetherPortal; }

// Direction.Axis of the two a portal stands in: X (its blocks go from east to west) or Z.
enum : u32 { kAxisX, kAxisZ };
u32 axis_of_portal(BlockState s) { return (s - world::block_info_of(s).first_state) / props::nether_portal::kAxisStride; }

}  // namespace

// PortalShape: a frame of obsidian about air, fire or portal - 2 to 21 wide, 3 to 21 high - in one of the two axes,
// from its lowest corner on the side `right` comes from (WEST of a frame along X, SOUTH of one along Z), with how many
// of its blocks are portal already. Its blocks are read through the game, as `level.getBlockState` reads them.
struct PortalShape {
    static constexpr i32 kMinWidth = 2, kMaxWidth = 21, kMinHeight = 3, kMaxHeight = 21;
    u32 axis = kAxisX;
    u32 right = world::kWest;  // rightDir
    i32 portal_blocks = 0;     // numPortalBlocks
    BlockPos bottom_left;
    i32 height = 0, width = 0;

    bool valid() const { return width >= kMinWidth && width <= kMaxWidth && height >= kMinHeight && height <= kMaxHeight; }
    bool complete() const { return valid() && portal_blocks == width * height; }

    // getDistanceUntilEdgeAboveFrame: how far, from `pos` in `dir`, the row runs over obsidian until obsidian stands in
    // it - 0 where it runs into anything else, or over anything else, or 22 blocks.
    static i32 edge_above_frame(const Game& g, BlockPos pos, u32 dir) {
        for (i32 width = 0; width <= 21; ++width) {
            const BlockPos at = step(pos, dir, width);
            const BlockState s = g.state_for_client(at);
            if (!empty(s)) return frame(s) ? width : 0;
            if (!frame(g.state_for_client({at.x, at.y - 1, at.z}))) return 0;
        }
        return 0;
    }
    // calculateBottomLeft: down through what is empty - 21 blocks at the most, not below the world - then to the edge
    // on the left. False: there is none.
    static bool bottom_left_of(const Game& g, u32 right, BlockPos pos, BlockPos& out) {
        const i32 min_y = std::max(g.world_.min_y(), pos.y - 21);
        while (pos.y > min_y && empty(g.state_for_client({pos.x, pos.y - 1, pos.z}))) --pos.y;
        const u32 left = world::opposite(right);
        const i32 edge = edge_above_frame(g, pos, left) - 1;
        if (edge < 0) return false;
        out = step(pos, left, edge);
        return true;
    }
    // getDistanceUntilTop: up the rows, each with obsidian at both ends and nothing but what is empty between - the
    // portal blocks of them counted.
    static i32 distance_until_top(const Game& g, BlockPos bottom_left, u32 right, i32 width, i32& portal_blocks) {
        for (i32 height = 0; height < 21; ++height) {
            const BlockPos row{bottom_left.x, bottom_left.y + height, bottom_left.z};
            if (!frame(g.state_for_client(step(row, right, -1)))) return height;
            if (!frame(g.state_for_client(step(row, right, width)))) return height;
            for (i32 i = 0; i < width; ++i) {
                const BlockState s = g.state_for_client(step(row, right, i));
                if (!empty(s)) return height;
                if (nether_portal(s)) ++portal_blocks;
            }
        }
        return 21;
    }
    // hasTopFrame
    static bool top_frame(const Game& g, BlockPos bottom_left, u32 right, i32 width, i32 height) {
        for (i32 i = 0; i < width; ++i)
            if (!frame(g.state_for_client(step({bottom_left.x, bottom_left.y + height, bottom_left.z}, right, i)))) return false;
        return true;
    }
    // findAnyShape
    static PortalShape any(const Game& g, BlockPos pos, u32 axis) {
        PortalShape shape;
        shape.axis = axis;
        shape.right = axis == kAxisX ? world::kWest : world::kSouth;
        if (!bottom_left_of(g, shape.right, pos, shape.bottom_left)) {
            shape.bottom_left = pos;
            return shape;
        }
        // calculateWidth
        const i32 width = edge_above_frame(g, shape.bottom_left, shape.right);
        if (width < kMinWidth || width > kMaxWidth) return shape;
        shape.width = width;
        // calculateHeight
        const i32 height = distance_until_top(g, shape.bottom_left, shape.right, width, shape.portal_blocks);
        shape.height = height < kMinHeight || height > kMaxHeight || !top_frame(g, shape.bottom_left, shape.right, width, height)
                           ? 0
                           : height;
        return shape;
    }
    // findEmptyPortalShape: findPortalShape with "shape.isValid() && shape.numPortalBlocks == 0" - in the axis asked
    // for, else in the other.
    static bool find_empty(const Game& g, BlockPos pos, u32 preferred, PortalShape& out) {
        const auto empty_frame = [](const PortalShape& s) { return s.valid() && s.portal_blocks == 0; };
        out = any(g, pos, preferred);
        if (empty_frame(out)) return true;
        out = any(g, pos, preferred == kAxisX ? kAxisZ : kAxisX);
        return empty_frame(out);
    }
};

// createPortalBlocks: every block of the frame's inside a portal of its axis - "level.setBlock(pos, portalState, 18)",
// in the order of BlockPos.betweenClosed (x, then y, then z).
void Game::create_portal_blocks(const PortalShape& shape) {
    const BlockState portal =
        static_cast<BlockState>(world::block_info_of(static_cast<BlockState>(gen::block::kNetherPortal)).first_state +
                                shape.axis * props::nether_portal::kAxisStride);
    const BlockPos a = shape.bottom_left, b = step({a.x, a.y + shape.height - 1, a.z}, shape.right, shape.width - 1);
    const i32 x0 = std::min(a.x, b.x), x1 = std::max(a.x, b.x), z0 = std::min(a.z, b.z), z1 = std::max(a.z, b.z);
    for (i32 z = z0; z <= z1; ++z)
        for (i32 y = a.y; y <= b.y; ++y)
            for (i32 x = x0; x <= x1; ++x) set_block({x, y, z}, portal, kUpdateClients | kUpdateKnownShape);
}

// BaseFireBlock.inPortalDimension: "level.dimension() == Level.OVERWORLD || level.dimension() == Level.NETHER". On a server
// without the nether no dimension is one of them: a fire in a frame is a fire. (In vanilla, which has a nether, a portal without
// one would be lit and lead nowhere, as an end portal's does here, whose eyes are gone by then: nobody is made to wonder about
// this one.)
bool Game::in_portal_dimension() const {
    return there_.has(kNetherDimension) && (dimension_ == kOverworldDimension || dimension_ == kNetherDimension);
}

// BaseFireBlock.onPlace, of a fire that was no fire before: "if (inPortalDimension(level)) { Optional<PortalShape>
// optionalShape = PortalShape.findEmptyPortalShape(level, pos, Direction.Axis.X); if (optionalShape.isPresent()) {
// optionalShape.get().createPortalBlocks(level); return; } }". True: the portal is lit.
bool Game::light_nether_portal(BlockPos pos) {
    if (!in_portal_dimension()) return false;
    PortalShape shape;
    if (!PortalShape::find_empty(*this, pos, kAxisX, shape)) return false;
    create_portal_blocks(shape);
    return true;
}

// BaseFireBlock.isPortal: in a dimension of portals, beside obsidian, the inside of an empty frame - in the axis to the
// left of `forward` where that is a way to look ("forwardDirection.getCounterClockWise().getAxis()"), else in one
// drawn ("Direction.Plane.HORIZONTAL.getRandomAxis(level.getRandom())": a dispenser that faces up or down).
bool Game::fire_is_portal(BlockPos pos, u32 forward) {
    if (!in_portal_dimension()) return false;
    for (u32 face = 0; face < 6; ++face) {  // (Direction.values(): down, up, north, south, west, east)
        if (!frame(state_for_client(step(pos, face)))) continue;
        u32 preferred;
        if (forward >= world::kNorth) {
            const u32 left = world::shapes::kCounterClockwise[forward];
            preferred = left == world::kWest || left == world::kEast ? kAxisX : kAxisZ;
        } else {
            preferred = random_int(2) == 0 ? kAxisX : kAxisZ;  // (Util.getRandom of {X, Z})
        }
        PortalShape shape;
        return PortalShape::find_empty(*this, pos, preferred, shape);
    }
    return false;
}

// NetherPortalBlock.updateShape: "boolean wrongAxis = axis != updateAxis && updateAxis.isHorizontal(); return !wrongAxis
// && !neighbourState.is(this) && !PortalShape.findAnyShape(level, pos, axis).isComplete() ? Blocks.AIR.defaultBlockState()
// : super.updateShape(...)" - a block of a portal whose frame is no longer whole is air, as soon as a neighbour above,
// below or in its own plane changes.
BlockState Game::nether_portal_update_shape(BlockState state, BlockPos pos, u32 dir, BlockState neighbour) {
    const u32 axis = axis_of_portal(state);
    const bool horizontal = dir >= world::kNorth;
    const u32 update_axis = dir == world::kWest || dir == world::kEast ? kAxisX : kAxisZ;
    const bool wrong_axis = horizontal && axis != update_axis;
    if (wrong_axis || nether_portal(neighbour) || PortalShape::any(*this, pos, axis).complete()) return state;
    return world::kAir;
}

// The entityInside of the three, from physics (Body::told -> Game::entity_inside), a player as anything else: what
// is in one is handed on. (Entity.canUsePortal, the first thing each asks, is set_inside_portal's.)
void Game::portal_entity_inside(u32 row, const BlockInfo& info, BlockPos pos) {
    switch (info.kind) {
        case block_kind::kNetherPortal:
            set_inside_portal(row, PortalKind::kNether, pos);
            break;  // NetherPortalBlock
        // EndPortalBlock: what meets its slab (phys::check_inside_leg). Whether a player is shown the credits instead is
        // set_inside_portal's to ask ("level.dimension() == Level.END && entity instanceof ServerPlayer player &&
        // !player.seenCredits").
        case block_kind::kEndPortal: set_inside_portal(row, PortalKind::kEnd, pos); break;
        // EndGatewayBlock: "if (... blockEntity instanceof TheEndGatewayBlockEntity endGatewayBlockEntity &&
        // !endGatewayBlockEntity.isCoolingDown()) { entity.setAsInsidePortal(this, pos);
        // TheEndGatewayBlockEntity.triggerCooldown(level, pos, state, endGatewayBlockEntity); }" - the cooldown it
        // starts comes after canUsePortal, which is set_inside_portal's: it is started there (trigger_cooldown).
        case block_kind::kEndGateway: {
            const Gateway* g = gateway_at(pos);
            const bool pearl = ents_.type[row] == entity_type::kEnderPearl;
            const u32 slot = ents_.slot[row];
            if (g && g->cooldown <= 0) set_inside_portal(row, PortalKind::kGateway, pos);
            // ThrownEnderpearl.onInsideBlock: "if (state.is(Blocks.END_GATEWAY) && getOwner() instanceof ServerPlayer player)
            // player.onInsideBlock(state)" - who threw it has been in the gateway. (A player itself: Game::tick_player_body.)
            if (UNLIKELY(pearl) && is_shot(slot))
                if (const u32 owner = shot_owner(slot); owner < players_.size())
                    Criteria::enter_block(*this, owner, info.first_state);
            break;
        }
        default: break;
    }
}

// ServerLevel.anyPlayerCloseEnoughForSpawning(pos), of the chunk (cx, cz): whoever has chunks made around them - a
// spectator too, by the game rule spectators_generate_chunks - and is within five chunks of it ("Mth.floor(8.0f /
// Mth.SQRT_OF_TWO)": the square inside the circle of eight) is near enough; from there to eight chunks away it is a player who is
// no spectator and within 128 blocks of the middle of the chunk, flat (DistanceManager.hasPlayersNearby, then
// ChunkMap.anyPlayerCloseEnoughForSpawningInternal).
bool Game::player_near_to_spawn(i32 cx, i32 cz) const {
    bool about = false, near = false;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (ents_.flags[pi] & entity::flag::kGone) continue;
        const i32 away = std::max(std::abs(pcx_[pi] - cx), std::abs(pcz_[pi] - cz));
        if (LIKELY(pload_[pi] != 0)) {  // (DistanceManager.addPlayer: not of one that is ignored)
            if (away <= 5) return true;
            about |= away <= 8;
        }
        if (players_[pi].spectator()) continue;
        const double dx = static_cast<double>(cx * 16 + 8) - ents_.x[pi], dz = static_cast<double>(cz * 16 + 8) - ents_.z[pi];
        near |= dx * dx + dz * dz < 16384.0;
    }
    return about && near;
}

// NetherPortalBlock.randomTick: where the dimension has it - the overworld - a zombified piglin comes out of the portal now
// and then, three times as often in a hard game as in an easy one: at the foot of the portal's column, where what that
// stands on is ground for one. It has the cooldown of whoever has just crossed, and does not go straight back in.
void Game::random_tick_portal(BlockPos pos) {
    if (!spawning_monsters() || difficulty_ == Difficulty::kPeaceful) return;
    if (!type_of(kDimensions[dimension_]).nether_portal_spawns_piglins) return;
    if (random_int(2000) >= static_cast<u32>(difficulty_)) return;  // Difficulty.getId
    if (!player_near_to_spawn(pos.x >> 4, pos.z >> 4)) return;
    while (world::block_info_of(state_for_client(pos)).kind == block_kind::kNetherPortal) --pos.y;
    constexpr u32 kType = gen::entity_type::kZombifiedPiglin;
    if (!valid_spawn(state_for_client(pos), kType) || ents_.full()) return;
    // EntityType.spawn(level, pos.above(), STRUCTURE): made at the middle of the block's foot, turned anywhere, finalized,
    // added, and heard ("mob.playAmbientSound()").
    const float yaw = wrap_degrees(random_float() * 360.0f);
    const u32 slot =
        summon(kType, static_cast<double>(pos.x) + 0.5, static_cast<double>(pos.y + 1), static_cast<double>(pos.z) + 0.5, yaw);
    finalize_spawn(slot, nullptr, SpawnReason::kStructure);
    const u32 row = ents_.by_slot(slot);
    if (row == kNone) return;
    if (const ai::Mind* m = mind_of(slot)) play_ambient_sound(row, *m);
    set_portal_cooldown(row);
}

// ---------------------------------------------------------------------------- the end portal

namespace {

// EndPortalFrameBlock.getOrCreatePortalShape: one aisle of five rows of five - "?vvv?", ">???<", ">???<", ">???<",
// "?^^^?" - where '?' is anything (BlockStatePredicate.ANY) and each of the others a frame with its eye, facing SOUTH
// ('^'), WEST ('>'), NORTH ('v') or EAST ('<'). (Here '.' is the '?': three of them and a '<' would be a trigraph.)
constexpr char kPortalRows[5][6] = {".vvv.", ">...<", ">...<", ">...<", ".^^^."};

bool pattern_cell(char c, BlockState s) {
    if (c == '.') return true;
    if (world::block_info_of(s).kind != block_kind::kEndPortalFrame) return false;
    const u32 off = s - world::block_info_of(s).first_state;
    if (off / props::end_portal_frame::kEyeStride != 0) return false;  // (eye: true, false)
    const u32 facing = world::kNorth + off % 4;                        // (facing: north, south, west, east)
    return facing == (c == '^' ? world::kSouth : c == '>' ? world::kWest : c == 'v' ? world::kNorth : world::kEast);
}

// Vec3i.cross
void cross(const i32 a[3], const i32 b[3], i32 out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

}  // namespace

// EnderEyeItem.useOn: into a frame without an eye an eye goes - what stands in the eye's place is put on top of it
// (Block.pushEntitiesUp: what SHAPE_FULL has more than SHAPE_EMPTY, the eye's column eight sixteenths wide from
// thirteen up), "level.setBlock(pos, newState, 2)", the comparators beside it are told, the eye is gone
// ("context.getItemInHand().shrink(1)" - not a creative player's: ServerPlayerGameMode.useItemOn, "if
// (player.hasInfiniteMaterials()) ... itemStack.setCount(count)"), and it is seen (level event 1503). Then where the frames make
// the ring of getOrCreatePortalShape, the nine blocks inside it are destroyed - what was there drops - and are the end portal
// ("level.setBlock(portalBlockPos, Blocks.END_PORTAL.defaultBlockState(), 2)"), and the whole server hears it.
Game::Used Game::use_ender_eye(u32 pi, const sb::UseItemOn& u) {
    const BlockPos pos = u.pos;
    const BlockState target = state_for_client(pos);
    const BlockInfo& info = world::block_info_of(target);
    if (info.kind != block_kind::kEndPortalFrame || (target - info.first_state) / props::end_portal_frame::kEyeStride == 0)
        return Used::kPass;
    const BlockState with_eye = static_cast<BlockState>(target - props::end_portal_frame::kEyeStride);
    push_entities_up({{pos.x + 0.25, pos.y + 0.8125, pos.z + 0.25}, {pos.x + 0.75, pos.y + 1.0, pos.z + 0.75}});
    set_block(pos, with_eye, kUpdateClients);
    update_neighbour_for_output_signal(pos, world::block_of(target));
    consume(pi, u.hand);
    level_event(kLevelEventEndPortalFrameFill, pos, 0);
    // BlockPattern.find: the pattern's front top left anywhere from `pos` to four blocks on in x, y and z (x first), in
    // each of the 24 ways a pattern can lie (forwards, then up, each of Direction.values(), up neither forwards nor its
    // opposite) - the first that matches. (BlockPattern.matches: by x, then y; the one aisle at z 0.)
    for (i32 tz = 0; tz < 5; ++tz) {
        for (i32 ty = 0; ty < 5; ++ty) {
            for (i32 tx = 0; tx < 5; ++tx) {
                const BlockPos origin{pos.x + tx, pos.y + ty, pos.z + tz};
                for (u32 fwd = 0; fwd < 6; ++fwd) {
                    for (u32 up = 0; up < 6; ++up) {
                        if (up == fwd || up == world::opposite(fwd)) continue;
                        const i32 f[3] = {world::kStepX[fwd], world::kStepY[fwd], world::kStepZ[fwd]};
                        const i32 v[3] = {world::kStepX[up], world::kStepY[up], world::kStepZ[up]};
                        i32 r[3];
                        cross(f, v, r);
                        bool matches = true;
                        for (i32 x = 0; x < 5 && matches; ++x) {
                            for (i32 y = 0; y < 5 && matches; ++y) {
                                // translateAndRotate(origin, forwards, up, right = x, down = y, forwards = 0)
                                const BlockPos at{origin.x - v[0] * y + r[0] * x, origin.y - v[1] * y + r[1] * x,
                                                  origin.z - v[2] * y + r[2] * x};
                                matches = pattern_cell(kPortalRows[y][x], state_for_client(at));
                            }
                        }
                        if (!matches) continue;
                        // "match.getFrontTopLeft().offset(-3, 0, -3)": the nine from there, by x then z.
                        const BlockPos corner{origin.x - 3, origin.y, origin.z - 3};
                        for (i32 x = 0; x < 3; ++x) {
                            for (i32 z = 0; z < 3; ++z) {
                                const BlockPos at{corner.x + x, corner.y, corner.z + z};
                                break_block(at, true);
                                set_block(at, static_cast<BlockState>(gen::block::kEndPortal), kUpdateClients);
                            }
                        }
                        global_level_event(kLevelEventEndPortalSpawn, {corner.x + 1, corner.y, corner.z + 1}, 0);
                        return Used::kSuccess;
                    }
                }
            }
        }
    }
    return Used::kSuccess;
}

// ServerLevel.globalLevelEvent: every player of this dimension is told, from the middle of the block if it is nearer than 32
// blocks, else from 32 blocks its way - a packet each, for each is told another place. Who is in another dimension hears it
// where it stands: a word for the other games (Tell::kLevelEvent), a loop later. Without the game rule global_sound_events
// it is a level event like any other: "levelEvent(null, type, pos, data)".
void Game::global_level_event(u32 type, BlockPos pos, i32 data) {
    if (UNLIKELY(!global_sound_events_)) return level_event(type, pos, data);
    const double cx = pos.x + 0.5, cy = pos.y + 0.5, cz = pos.z + 0.5;  // Vec3.atCenterOf
    const u32 n = static_cast<u32>(players_.size());
    for (u32 i = 0; i < n; ++i) {
        const double dx = cx - ents_.x[i], dy = cy - ents_.y[i], dz = cz - ents_.z[i];
        double sx = cx, sy = cy, sz = cz;
        if (dx * dx + dy * dy + dz * dz >= 32.0 * 32.0) {
            const double len = std::sqrt(dx * dx + dy * dy + dz * dz);  // Vec3.normalize (never under 1.0E-5F here)
            sx = ents_.x[i] + dx / len * 32.0, sy = ents_.y[i] + dy / len * 32.0, sz = ents_.z[i] + dz / len * 32.0;
        }
        send(i, cb::LevelEvent{type, floor_int(sx), floor_int(sy), floor_int(sz), data, true});  // BlockPos.containing
    }
    const Tell tell{Tell::kLevelEvent};
    const i32 event[2] = {static_cast<i32>(type), data};
    say(MailKind::kTell, {reinterpret_cast<const u8*>(&tell), sizeof tell}, {reinterpret_cast<const u8*>(event), sizeof event});
}

// ---------------------------------------------------------------------------- the end gateway

Gateway* Game::gateway_of(u32 gadget) {
    const i32 entry = gadgets_[gadget].value - 1;
    return entry >= 0 && static_cast<usize>(entry) < gateways_.size() && gateways_[entry].gadget == gadget ? &gateways_[entry]
                                                                                                           : nullptr;
}

Gateway* Game::gateway_at(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) ||
        world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind != block_kind::kEndGateway)
        return nullptr;
    return gateway_of(ref->data);
}

void Game::new_gateway(u32 gadget) {
    u32 entry;
    if (!gateway_free_.empty()) {
        entry = gateway_free_.back();
        gateway_free_.pop_back();
    } else {
        entry = static_cast<u32>(gateways_.size());
        gateways_.emplace_back();
    }
    gateways_[entry] = {};
    gateways_[entry].gadget = gadget;
    gadgets_[gadget].value = static_cast<i32>(entry) + 1;
}

void Game::gateway_freed(u32 gadget) {
    if (Gateway* g = gateway_of(gadget)) {
        *g = {};
        gateway_free_.push_back(static_cast<u32>(g - gateways_.data()));
    }
}

// TheEndGatewayBlockEntity.loadAdditional: "this.age = input.getLongOr("Age", 0L)", "this.exitPortal =
// input.read("exit_portal", BlockPos.CODEC).filter(Level::isInSpawnableBounds).orElse(null)", "this.exactTeleport =
// input.getBooleanOr("ExactTeleport", false)" - each whatever it was before. (Its cooldown is not saved.)
void Game::read_gateway_tag(nbt::Tag tag, Gateway& g) {
    g.age = long_or(tag, "Age", 0);
    i32 at[3];
    g.exit = three_ints(tag.get("exit_portal"), at) && in_spawnable_bounds(at[0], at[1], at[2]);
    for (u32 i = 0; i < 3; ++i) g.exit_portal[i] = g.exit ? at[i] : 0;
    g.exact = bool_or(tag, "ExactTeleport", false);
}

// TheEndGatewayBlockEntity.saveAdditional: "output.putLong("Age", this.age)", "output.storeNullable("exit_portal",
// BlockPos.CODEC, this.exitPortal)" - an array of three ints - and "if (this.exactTeleport) output.putBoolean(
// "ExactTeleport", true)". It is also what its clients are shown (getUpdateTag: saveCustomOnly).
void Game::write_gateway(const Gateway& g, nbt::Writer& w) {
    w.put_long("Age", g.age);
    if (g.exit) w.put_int_array("exit_portal", g.exit_portal);
    if (g.exact) w.put_byte("ExactTeleport", 1);
}

// The tag its record keeps: what it saves and its components, written as it is now (its age counts every tick, and
// is written when the chunk is).
void Game::gateway_record(u32 gadget, base::ByteBuf& out) const {
    out.clear();
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    if (const Gateway* g = const_cast<Game*>(this)->gateway_of(gadget)) write_gateway(*g, w);
    nbt::Doc doc;
    if (const nbt::Tag components = kept_entry(gadgets_[gadget].keep, "components", doc); components.type == nbt::kCompound)
        w.put_raw("components", nbt::kCompound, components.bytes());
    w.end_compound();
}

// What its clients are told of it (getUpdateTag: what it saves, its components not), for the chunk's packet and with
// every change of its block (its getUpdatePacket). Its age is told as it was when this was last asked - when it was
// made, read, changed (setChanged) and in every tick while it is spawning - for a client shows nothing of an age of 200
// or more (getSpawnPercent).
void Game::show_gateway(BlockPos pos) {
    const Gateway* g = gateway_at(pos);
    if (!g) return;
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_gateway(*g, w);
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// BlockEntity.setChanged(level, pos, state): its chunk is to be saved again, and the comparators that read it hear
// ("level.updateNeighbourForOutputSignal(worldPosition, blockState.getBlock())"). `shown`: what its clients would be
// told of it changed.
void Game::gateway_changed(BlockPos pos, bool shown) {
    world_.mark_dirty(pos.x, pos.z);
    update_neighbour_for_output_signal(pos, world::block_of(world_.block(pos.x, pos.y, pos.z)));
    if (shown) show_gateway(pos);
}

// TheEndGatewayBlockEntity.portalTick, of every gateway in a chunk that ticks: a tick older; cooling down by a tick -
// or, every 2400th tick of its age, cooling down anew (it draws the eye); changed where it stopped spawning or cooling.
void Game::tick_gateways() {
    for (usize i = 0; i < gateways_.size(); ++i) {
        if (gateways_[i].gadget == kNone) continue;
        const Gadget& gadget = gadgets_[gateways_[i].gadget];
        const BlockPos pos{gadget.x, gadget.y, gadget.z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking || !in_border(pos))) continue;
        Gateway& g = gateways_[i];
        const bool spawning = g.age < kGatewaySpawnTime, cooling = g.cooldown > 0;
        g.age = java_add(g.age, i64{1});  // (a tag may have said 2^63 - 1)
        if (cooling) {
            // (Whoever has come to stand in it meanwhile was taken nowhere, and may be at rest by now: with its next tick it is
            // asked again, which in vanilla it was in every one of these.)
            if (--g.cooldown == 0) wake_near(pos);
        } else if (g.age % kGatewayAttentionInterval == 0) {
            trigger_cooldown(pos, pos);  // (which is a setChanged of its own)
        }
        if (spawning != (g.age < kGatewaySpawnTime) || cooling != (g.cooldown > 0))
            gateway_changed(pos, true);
        else if (UNLIKELY(spawning))
            show_gateway(pos);
    }
}

// TheEndGatewayBlockEntity.triggerCooldown: "entity.teleportCooldown = 40; level.blockEvent(pos, blockState.getBlock(),
// 1, 0); setChanged(level, pos, blockState)". The `pos` that entityInside is given is the one BlockPos of the walk over the
// blocks an entity is in, which goes on from there while the event waits with it: by the time that is run it is the last of
// those blocks (`told_at`: phys::Scratch::walk_ends). So of an item, which is in the gateway alone, clients see the beam, and
// the event sets the forty ticks once more, a tick later: the next is let in after forty-one. Of whoever is in the block above
// it too - an armor stand, a cow, a player on their feet - there is no gateway at that place, nobody is told, and it is forty.
void Game::trigger_cooldown(BlockPos pos, BlockPos told_at) {
    Gateway* g = gateway_at(pos);
    if (!g) return;
    g->cooldown = kGatewayCooldownTime;
    block_event(told_at.x, told_at.y, told_at.z, kEventCooldown, 0, world::block_of(world_.block(pos.x, pos.y, pos.z)));
    gateway_changed(pos, true);
}

bool Game::gateway_exit_portal(BlockPos pos, BlockPos& out) {
    const Gateway* g = gateway_at(pos);
    if (!g || !g->exit) return false;
    out = {g->exit_portal[0], g->exit_portal[1], g->exit_portal[2]};
    return true;
}

bool Game::gateway_exact_teleport(BlockPos pos) {
    const Gateway* g = gateway_at(pos);
    return g && g->exact;
}

bool Game::gateway_cooling_down(BlockPos pos) {
    const Gateway* g = gateway_at(pos);
    return g && g->cooldown > 0;  // isCoolingDown
}

// TheEndGatewayBlockEntity.triggerEvent: "if (b0 == 1) { this.teleportCooldown = 40; return true; }" - its clients are
// told; anything else is BlockEntity's: false.
bool Game::gateway_trigger_event(BlockPos pos, u8 b0) {
    if (b0 != kEventCooldown) return false;
    if (Gateway* g = gateway_at(pos)) g->cooldown = kGatewayCooldownTime;
    return true;
}

}  // namespace server
