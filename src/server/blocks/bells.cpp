// SPDX-License-Identifier: GPL-3.0-or-later
// The bell: on the floor, under a ceiling, on a wall or between two - and it rings for a click on its side, for what
// flies into its side, for a signal that comes and for a burst of wind.
//
// From the 26.3 jar, each function names the method it follows: BellBlock (getStateForPlacement, canSurvive,
// getConnectedDirection, updateShape, neighborChanged, useWithoutItem, onProjectileHit, onHit, isProperHit,
// attemptToRing, onExplosionHit), BellBlockEntity (onHit, triggerEvent, updateEntities, serverTick, makeRaidersGlow).
//
// A ring is its block entity's: a block event (1, the side it was struck on) - which its clients swing it by - and
// the sound. Its block entity keeps nothing (BellBlockEntity saves nothing of its own) and shows nothing but what it
// is (the chunk's packet names it, with no tag).
//
// While it swings, and as long as it remembers who was about, it has a record (Game::RingingBell): whoever hears it - a
// villager's brain remembers when - and the raiders within 32 blocks, for whom it hums, and which glow two seconds later.
#include "server/game.hpp"
#include "server/mobs/behaviors.hpp"
#include "server/mobs/goals.hpp"
#include "server/redstone/redstone.hpp"

#include PROTO_GEN_EFFECTS_HPP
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
    const u32 gadget = ref->data;
    if (dir == kNone) {
        const BlockState s = world_.block(pos.x, pos.y, pos.z);
        dir = facing(s, world::block_info_of(s));
    }
    block_event(pos.x, pos.y, pos.z, kEventRing, static_cast<u8>(dir));  // (Direction.get3DDataValue is its ordinal)
    play_sound(gen::sound::kBlockBellUse, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 2.0f, 1.0f);
    game_event(events::kBlockChange, pos, by);
    RingingBell& ring = ringing_bell(gadget);  // BellBlockEntity.onHit: "if (shaking) ticks = 0; else shaking = true"
    if (ring.shaking)
        ring.ticks = 0;
    else
        ring.shaking = true;
    return true;
}

// ---------------------------------------------------------------------------- who hears it (BellBlockEntity)

namespace {
constexpr i32 kSwings = 50;                     // DURATION
constexpr i64 kBetweenSearches = 60;            // MIN_TICKS_BETWEEN_SEARCHES
constexpr i32 kBeforeHum = 5, kHumsFor = 40;    // TICKS_BEFORE_RESONATION, MAX_RESONATION_TICKS
constexpr double kSearch = 48.0, kHear = 32.0;  // SEARCH_RADIUS and HIGHLIGHT_RAIDERS_RADIUS, HEAR_BELL_RADIUS
constexpr i32 kGlowFor = 60;                    // GLOW_DURATION
}  // namespace

// The record of a bell that is rung: made where it has none, as a block entity that nobody rang yet is. (By its gadget's number:
// a field of bells on one signal asks for each twice.)
Game::RingingBell& Game::ringing_bell(u32 gadget) {
    i32& entry = gadgets_[gadget].value;
    if (entry == 0) {
        bells_.emplace_back().gadget = gadget;
        entry = static_cast<i32>(bells_.size());
    }
    return bells_[static_cast<u32>(entry) - 1];
}

// ...and of one whose block entity is gone, broken or with its chunk: the pass that walks the list takes it out.
void Game::bell_freed(u32 gadget) {
    if (const i32 entry = gadgets_[gadget].value; entry != 0) bells_[static_cast<u32>(entry) - 1].gadget = kNone;
}

// "entity.isAlive() && !entity.isRemoved() && pos.closerToCenterThan(entity.position(), distance)": its row, or kNone.
u32 Game::hears_bell(const RingingBell& bell, entity::Handle who, double distance) const {
    const u32 row = ents_.resolve(who);
    if (row == kNone || !alive(row)) return kNone;
    const Gadget& at = gadgets_[bell.gadget];
    const double dx = at.x + 0.5 - ents_.x[row], dy = at.y + 0.5 - ents_.y[row], dz = at.z + 0.5 - ents_.z[row];
    return dx * dx + dy * dy + dz * dz < distance * distance ? row : kNone;
}

// triggerEvent, of a ring - false where there is no block entity: it looks who is about it - at most once in three seconds -,
// everybody near enough remembers the ring (HEARD_BELL_TIME, in a brain that has that), and it begins anew. (Of all that lives
// about it only those are kept of whom anything is asked: who has such a brain, and #raiders - the types of a Raider's class,
// gen_raids holds the tag to that.)
bool Game::bell_rings(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return false;
    RingingBell& b = ringing_bell(ref->data);
    const auto ears = [&](u32 row, auto&& f) {
        ai::Mind* m = mind_of(ents_.slot[row]);
        ai::Brain* brain = m ? brain_of(*m) : nullptr;
        if (brain == nullptr) return false;
        const ai::BrainDef& d = brain_def(brain->def);
        if (d.type->slot_of[mobs::kMemoryHeardBellTime] == mobs::kNoSlot) return false;
        f(*brain, d);
        return true;
    };
    if (const i64 now = static_cast<i64>(time_); !b.looked || now > b.searched + kBetweenSearches) {
        b.looked = true, b.searched = now;
        living_in({{pos.x - kSearch, pos.y - kSearch, pos.z - kSearch},
                   {pos.x + 1.0 + kSearch, pos.y + 1.0 + kSearch, pos.z + 1.0 + kSearch}},
                  b.near);
        std::erase_if(b.near, [&](entity::Handle who) {
            const u32 row = ents_.resolve(who);
            return !listed(mobs::raiders::kRaidersTag, ents_.type[row]) && !ears(row, [](ai::Brain&, const ai::BrainDef&) {});
        });
    }
    for (const entity::Handle who : b.near)
        if (const u32 row = hears_bell(b, who, kHear); row != kNone)
            ears(row, [&](ai::Brain& brain, const ai::BrainDef& d) {
                ai::set_time(brain, d, mobs::kMemoryHeardBellTime, static_cast<i64>(time_));
                stir(ents_.slot[row]);
            });
    b.resonation_ticks = b.ticks = 0;
    b.shaking = true;
    return true;
}

// serverTick, of those that were rung: a bell that has swung for five ticks hums if a raider is near, and when it has hummed for
// forty every raider about it is seen through the walls for three seconds.
void Game::tick_bells() {
    const auto raider = [&](const RingingBell& b, entity::Handle who, double distance) {
        const u32 row = hears_bell(b, who, distance);
        return row != kNone && listed(mobs::raiders::kRaidersTag, ents_.type[row]) ? row : kNone;
    };
    for (usize i = 0; i < bells_.size();) {
        RingingBell& b = bells_[i];
        if (LIKELY(b.gadget != kNone)) {
            const BlockPos pos{gadgets_[b.gadget].x, gadgets_[b.gadget].y, gadgets_[b.gadget].z};
            const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
            if (UNLIKELY(!chunk || !chunk->ticking || !in_border(pos))) {  // Level.shouldTickBlocksAt: it waits
                ++i;
                continue;
            }
            if (b.shaking) ++b.ticks;
            if (b.ticks >= kSwings) b.shaking = false, b.ticks = 0;
            if (b.ticks >= kBeforeHum && b.resonation_ticks == 0 &&
                std::any_of(b.near.begin(), b.near.end(), [&](entity::Handle who) { return raider(b, who, kHear) != kNone; })) {
                b.resonating = true;
                play_sound(gen::sound::kBlockBellResonate, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
                           1.0f);
            }
            if (b.resonating && b.resonation_ticks < kHumsFor) {
                ++b.resonation_ticks;
            } else if (b.resonating) {  // makeRaidersGlow
                for (const entity::Handle who : b.near)
                    if (const u32 row = raider(b, who, kSearch); row != kNone)
                        add_effect(row, entity::Effect{kGlowFor, static_cast<u8>(gen::effect::kGlowing), 0});
                b.resonating = false;
            }
            // (The next ring looks about it anew, whatever is remembered of this one: there is nothing more to it.)
            if (b.shaking || b.resonating || static_cast<i64>(time_) <= b.searched + kBetweenSearches) {
                ++i;
                continue;
            }
            gadgets_[b.gadget].value = 0;
        }
        if (i + 1 != bells_.size()) {
            b = std::move(bells_.back());
            if (b.gadget != kNone) gadgets_[b.gadget].value = static_cast<i32>(i + 1);
        }
        bells_.pop_back();
    }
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
    if (ring_bell(pos, face, pi)) award_stat(pi, stat::gen::kBellRing);  // "if (didRing && player != null)"
    return Used::kSuccess;
}

// BellBlock.onProjectileHit -> onHit: what flies into the side of it rings it (`by`: the player who shot it, or kNone).
void Game::bell_shot(BlockState state, BlockPos pos, u32 face, double y, u32 by) {
    if (bell_struck(state, face, y) && ring_bell(pos, face, by) && by != kNone) award_stat(by, stat::gen::kBellRing);
}

// BellBlock.neighborChanged: a signal that comes rings it; it is `powered` while the signal lasts.
void Game::bell_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos) {
    const bool signal = has_neighbour_signal(pos);
    if (signal == powered(state, info)) return;
    if (signal) ring_bell(pos, kNone);
    set_block(pos, made(info, attachment(state, info), facing(state, info), signal));
}

}  // namespace server
