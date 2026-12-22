// SPDX-License-Identifier: GPL-3.0-or-later
// The bell: on the floor, under a ceiling, on a wall or between two - and it rings for a click on its side, for what
// flies into its side, for a signal that comes and for a burst of wind.
//
// From the 26.3 jar, each function names the method it follows: BellBlock (getStateForPlacement, canSurvive,
// getConnectedDirection, updateShape, neighborChanged, useWithoutItem, onProjectileHit, onHit, isProperHit,
// attemptToRing, onExplosionHit), BellBlockEntity (onHit, triggerEvent).
//
// A ring is its block entity's: a block event (1, the side it was struck on) - which its clients swing it by - and
// the sound. Its block entity keeps nothing (BellBlockEntity saves nothing of its own) and shows nothing but what it
// is (the chunk's packet names it, with no tag).
//
// What is NOT here: what its tick does on the server - the raiders within 48 blocks that it makes glow, though one of
// them thinks by now (a vindicator), and the villagers that hear it (HEARD_BELL_TIME), of whom none does (its shaking is
// the client's to show); the statistic of a bell rung; game events.
#include "server/game.hpp"
#include "server/redstone/redstone.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace bell = proto::gen::props::bell;
using redstone::step;

namespace {

enum : u32 { kFloor, kCeiling, kSingleWall, kDoubleWall };  // BellAttachType, as the states have it
constexpr u8 kEventRing = 1;                                // BellBlock.EVENT_BELL_RING

u32 attachment(BlockState s, const BlockInfo& info) { return (s - info.first_state) / bell::kAttachmentStride; }
u32 facing(BlockState s, const BlockInfo& info) { return world::kNorth + (s - info.first_state) / bell::kFacingStride % 4; }
bool powered(BlockState s, const BlockInfo& info) { return (s - info.first_state) % 2 == 0; }
BlockState made(const BlockInfo& info, u32 attach, u32 face, bool power) {
    return static_cast<BlockState>(info.first_state + attach * bell::kAttachmentStride +
                                   (face - world::kNorth) * bell::kFacingStride + (power ? 0 : 1));
}
u32 axis(u32 dir) { return dir < world::kNorth ? 1 : dir < world::kWest ? 2 : 0; }  // Direction.getAxis: x 0, y 1, z 2

// BellBlock.getConnectedDirection: of one on the floor up, under a ceiling down, on a wall away from it.
u32 connected(BlockState s, const BlockInfo& info) {
    const u32 a = attachment(s, info);
    return a == kFloor ? u32{world::kUp} : a == kCeiling ? u32{world::kDown} : world::opposite(facing(s, info));
}

}  // namespace

// BellBlock.canSurvive: under a ceiling, on a block whose middle holds it; else on a whole face of the block it is
// put against (FaceAttachedHorizontalDirectionalBlock.canAttach).
bool Game::bell_survives(BlockState state, BlockPos pos) const {
    const u32 towards = world::opposite(connected(state, world::block_info_of(state)));
    if (towards == world::kUp) return face_sturdy_center_at({pos.x, pos.y + 1, pos.z}, world::kDown);
    return face_sturdy_at(step(pos, towards), world::opposite(towards));
}

// BellBlock.getStateForPlacement: a click on the top or the bottom of a block puts it on the floor or under the
// ceiling, turned as its placer looks; a click on a side hangs it on that wall - between two walls where there is a
// whole face on the other side too - and failing that on the floor, or under the ceiling where there is no floor.
BlockState Game::bell_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block, BlockPos at) const {
    const u32 face = u.direction;
    if (face == world::kUp || face == world::kDown) {
        const BlockState s = made(block, face == world::kDown ? kCeiling : kFloor, horizontal_direction(ents_.yaw[pi]), false);
        return bell_survives(s, at) ? s : world::Section::kNoState;
    }
    const bool double_attached =
        axis(face) == 0
            ? face_sturdy_at({at.x - 1, at.y, at.z}, world::kEast) && face_sturdy_at({at.x + 1, at.y, at.z}, world::kWest)
            : face_sturdy_at({at.x, at.y, at.z - 1}, world::kSouth) && face_sturdy_at({at.x, at.y, at.z + 1}, world::kNorth);
    const u32 turned = world::opposite(face);
    BlockState s = made(block, double_attached ? kDoubleWall : kSingleWall, turned, false);
    if (bell_survives(s, at)) return s;
    s = made(block, face_sturdy_at({at.x, at.y - 1, at.z}, world::kUp) ? kFloor : kCeiling, turned, false);
    return bell_survives(s, at) ? s : world::Section::kNoState;
}

// BellBlock.updateShape: gone with what holds it - but one between two walls, which hangs on from the other; one
// between two walls that loses one hangs on the other; one on a wall that gets a whole face on its other side is
// between the two. (The face of the neighbour that a bell between walls asks about is the one that looks away from
// it: vanilla's.)
BlockState Game::bell_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir) {
    const u32 attach = attachment(state, info);
    const u32 towards = world::opposite(connected(state, info));
    if (towards == dir && !bell_survives(state, pos) && attach != kDoubleWall) return world::kAir;
    const u32 turned = facing(state, info);
    if (axis(dir) == axis(turned)) {
        const BlockPos at = step(pos, dir);
        if (attach == kDoubleWall && !face_sturdy_at(at, dir))
            return made(info, kSingleWall, world::opposite(dir), powered(state, info));
        if (attach == kSingleWall && world::opposite(towards) == dir && face_sturdy_at(at, turned))
            return made(info, kDoubleWall, turned, powered(state, info));
    }
    return state;
}

// BellBlock.attemptToRing and BellBlockEntity.onHit: it swings for the side it was struck on (`dir`; its facing
// where nobody struck it) - a block event - and is heard. False where it has no block entity of its own.
bool Game::ring_bell(BlockPos pos, u32 dir, u32 by) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return false;
    if (dir == kNone) {
        const BlockState s = world_.block(pos.x, pos.y, pos.z);
        dir = facing(s, world::block_info_of(s));
    }
    block_event(pos.x, pos.y, pos.z, kEventRing, static_cast<u8>(dir));  // (Direction.get3DDataValue is its ordinal)
    play_sound(gen::sound::kBlockBellUse, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 2.0f, 1.0f);
    game_event(events::kBlockChange, pos, by);
    return true;
}

// BellBlock.isProperHit: struck on a side, below its top fifth (where its frame is) - and on the floor on a side it
// faces, on a wall on a side across it; under a ceiling, on any.
bool Game::bell_struck(BlockState state, u32 face, double y) const {
    if (axis(face) == 1 || y > static_cast<double>(0.8124f)) return false;
    const BlockInfo& info = world::block_info_of(state);
    switch (attachment(state, info)) {
        case kFloor: return axis(facing(state, info)) == axis(face);
        case kSingleWall:
        case kDoubleWall: return axis(facing(state, info)) != axis(face);
        default: return true;
    }
}

// BellBlock.useWithoutItem -> onHit: a click on the side of it, where it hangs free, rings it.
Game::Used Game::use_bell(u32 pi, BlockPos pos, BlockState state, u32 hand) {
    if (hand != cb::SwingAnimation::kMainHand || !using_) return Used::kPass;
    const u32 face = using_->direction;
    if (!bell_struck(state, face, static_cast<double>(using_->cursor_y))) return Used::kPass;
    ring_bell(pos, face, pi);
    return Used::kSuccess;
}

// BellBlock.onProjectileHit -> onHit: what flies into the side of it rings it.
void Game::bell_shot(BlockState state, BlockPos pos, u32 face, double y, u32 by) {
    if (bell_struck(state, face, y)) ring_bell(pos, face, by);
}

// BellBlock.neighborChanged: a signal that comes rings it; it is `powered` while the signal lasts.
void Game::bell_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos) {
    const bool signal = has_neighbour_signal(pos);
    if (signal == powered(state, info)) return;
    if (signal) ring_bell(pos, kNone);
    set_block(pos, made(info, attachment(state, info), facing(state, info), signal));
}

}  // namespace server
