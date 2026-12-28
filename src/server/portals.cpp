// SPDX-License-Identifier: GPL-3.0-or-later
// What is no player goes from one dimension to another, and what a portal does to who is in it -
// docs/conventions/dimensions.md, step 6: "Entities cross".
//
//   Entity.teleportCrossDimension                              ->  cross_entity(), mail_crossers() where it leaves;
//                                                                  take_crossers(), place_crossers() where it arrives;
//                                                                  who sits on it: riders_cross(), and with a player there
//                                                                  it goes as that player does (server/travel.cpp)
//   TeleportCommand.performTeleport, of what is no player      ->  teleport_entity_across()
//   what a TeleportTransition needs of the level it leads to   ->  find_place()
//   Entity.setAsInsidePortal, handlePortal, PortalProcessor    ->  set_inside_portal(), ...
//
// An entity crosses as the record a chunk keeps of it, and of who rides it (server/save/persist.cpp: write_group, read_group):
// vanilla makes a new entity in the other level and loads it from the old one's saved tag ("newEntity.restoreFrom(this)"),
// so what survives a save survives a crossing, and what a tick works out again is worked out again. It is out of
// this world where that is decided - whoever saw it is told that it is gone - and in the other one a loop later:
// the first entry of that file's list of differences. The records go through the hub's hands (MailKind::kCross),
// which reads none of it: a server that stops knows so of everything that is between two games.
//
// The blocks themselves - what a portal is made of, how one is lit and how it breaks - are
// server/blocks/portal_blocks.cpp; their entityInside ends here.
#include <algorithm>
#include <cmath>
#include <vector>

#include "base/log.hpp"
#include "phys/mth.hpp"
#include "server/dimensions.hpp"
#include "server/game.hpp"
#include "server/locator.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/save/persist.hpp"
#include "world/collide.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;

namespace {

// BlockState.hasProperty(HORIZONTAL_AXIS) && is(NETHER_PORTAL): the one block that has the property and is a
// portal. Its two states are its axis: x, then z.
bool is_nether_portal(world::BlockState s) {
    return world::block_of(s) == world::block_of(static_cast<world::BlockState>(gen::block::kNetherPortal));
}
u8 portal_axis(world::BlockState s) { return static_cast<u8>(s - world::block_info_of(s).first_state); }

u64 chunk_key(i32 cx, i32 cz) { return (static_cast<u64>(static_cast<u32>(cx)) << 32) | static_cast<u32>(cz); }
i32 chunk_x(u64 key) { return static_cast<i32>(static_cast<u32>(key >> 32)); }
i32 chunk_z(u64 key) { return static_cast<i32>(static_cast<u32>(key)); }

// A game time by a clock that is `ahead` of the one it was read off: as long ago as it was, or as long yet. No earlier than
// `first`; and one that is too far off for a long - a tag may say any - is as far off as a long says.
constexpr i64 rebased(i64 at, i64 ahead, i64 first) {
    i64 now = 0;
    if (__builtin_add_overflow(at, ahead, &now)) return ahead > 0 ? INT64_MAX : first;
    return std::max(now, first);
}
static_assert(rebased(5000, -4100, 0) == 900 && rebased(5000, 4100, 0) == 9100 && rebased(3000, -4100, 1) == 1);
static_assert(rebased(INT64_MAX, 1, 0) == INT64_MAX && rebased(INT64_MIN, -1, 1) == 1);

}  // namespace

// ---------------------------------------------------------------------------- leaving

// Entity.teleportCrossDimension, the side of the level it leaves: "newEntity.restoreFrom(this);
// this.removeAfterChangingDimensions()". False - and nothing done: it is a player (server/travel.cpp), or there is
// no such game, or that game does not tick ("A game does not send a traveller to a game that stands").
bool Game::cross_entity(u32 row, u32 dimension, const Arrival& arrival) {
    if (row < players_.size() || dimension == dimension_ || game_stands(dimension)) return false;
    const u32 slot = ents_.slot[row];
    if (UNLIKELY(ents_.mounted(row))) {
        stop_riding(row);  // "if (!transition.asPassenger()) stopRiding()"
        if ((row = ents_.by_slot(slot)) == kNone) return false;
    }
    Arrival a = arrival;
    a.from = static_cast<u8>(dimension_);
    if (a.kind != Arrival::kExact) describe_arrival(row, a);
    // What goes is it, and whoever sits on it and is no player: one record of them all, of who sits on whom now, and of each as
    // it is when everybody has got off ("newEntity.restoreFrom(this)" stands behind ejectPassengers).
    std::vector<u32> all;
    group_of(slot, all);
    for (const u32 who : all)
        if (const auto fn = hooks_of(ents_.type[ents_.by_slot(who)]).teleports; UNLIKELY(fn != nullptr))
            fn(*this, ents_.by_slot(who));
    const std::vector<u32> on = seats_in(all);
    std::vector<entity::Handle> holders;
    if (UNLIKELY(!ents_.leads.none())) holders_of(slot, holders);
    const u32 player = UNLIKELY(is_vehicle(row)) ? riders_cross(slot, dimension, a) : kNone;
    cross_scratch_.clear();
    write_group(all, on, cross_scratch_);
    take_spectators(ents_.handle(ents_.by_slot(slot)), dimension, a);  // Entity.teleportSpectators
    if (UNLIKELY(player != kNone)) {
        Departure& d = *departure_of(ents_.by_slot(player));
        d.vehicle.resize(record::kOfBytes + 16);
        put_uuid(record::put_of(d.vehicle.data(), record::kEntitiesVersion), d.arrival.mount);
        d.vehicle.insert(d.vehicle.end(), cross_scratch_.data, cross_scratch_.data + cross_scratch_.len);
    } else {
        Crossers::One& one = crossers_to(dimension, record::kEntitiesVersion)->list.emplace_back();
        one.arrival = a;
        one.record.assign(cross_scratch_.data, cross_scratch_.data + cross_scratch_.len);
        one.time = time_;
    }
    // removeAfterChangingDimensions: "setRemoved(...); leashable.removeLeash()" - nobody sees it any more who could be told, no
    // lead is left behind, and what it was tied to hears of it. (The one that arrives has the lead in its tag, and looks there
    // for who holds it.)
    for (usize i = all.size(); i-- > 0;) remove_entity(all[i], true);
    for (const entity::Handle holder : holders) led_no_more(holder);
    return true;
}

// ...and whoever sits on it, before that: "ejectPassengers()", then "passenger.teleport(calculatePassengerTransition(transition,
// passenger))" of each, who has got off by then: it goes as far from where its vehicle does as it was put from that - and so do,
// before it, those who sit on it. Of a mob, which is in its vehicle's record, all that is left to do is to take along who looks
// through it. A player goes as a player does, by its connection's own way, and what it rides is not to be there without it, nor
// lost on the way. So the first of them has that with it, with everybody else who rides it and is no player - as its file has
// what it rides (PlayerData::vehicle): whatever becomes of the one becomes of the other -, and each of them is sent to where
// that goes (Arrival::rides). Who has it, by its slot; kNone: no player goes with it.
u32 Game::riders_cross(u32 slot, u32 dimension, const Arrival& arrival) {
    std::vector<u32> riders;
    ents_.riding.indirect(slot, riders);  // (each of them before those on it)
    std::vector<Uuid> mounts;
    for (const u32 who : riders) mounts.push_back(ents_.uuid[vehicle_of(ents_.by_slot(who))]);
    Arrival a = arrival;
    a.clock = static_cast<u8>(dimension_), a.wrote = time_;
    a.root = ents_.uuid[ents_.by_slot(slot)];
    u32 player = kNone;
    eject_passengers(ents_.by_slot(slot));
    for (usize i = 0; i < riders.size(); ++i) {
        eject_passengers(ents_.by_slot(riders[i]));
        const u32 row = ents_.by_slot(riders[i]);
        a.seat = carried(row, ents_.by_slot(slot));
        if (row >= players_.size()) {
            a.rides = a.carries = false, a.beside = true;
            take_spectators(ents_.handle(row), dimension, a);
            continue;
        }
        a.rides = true, a.carries = player == kNone, a.beside = false, a.place = static_cast<u32>(i);
        a.mount = mounts[i];
        if (mark_leaving(row, dimension, a) && player == kNone) player = riders[i];
    }
    return player;
}

// Entity.calculatePassengerTransition, and what PositionMoveRotation.calculateAbsolute makes of that: where somebody will be who
// sat there on what will be at `vehicle`.
Placed Game::behind(const Seat& seat, const Placed& vehicle) {
    Coming who;
    who.yaw = seat.yaw, who.pitch = seat.pitch, who.vx = seat.v[0], who.vy = seat.v[1], who.vz = seat.v[2];
    Placed at = vehicle;
    settle_motion(who, vehicle.told_yaw + (vehicle.relatives & kRelYRot ? 0.0f : seat.turned[0]),
                  vehicle.told_pitch + (vehicle.relatives & kRelXRot ? 0.0f : seat.turned[1]), vehicle.relatives, at);
    at.x = vehicle.x + seat.at[0], at.y = vehicle.y + seat.at[1], at.z = vehicle.z + seat.at[2];
    return at;
}

// PositionMoveRotation.of(entity) and Entity.getDimensions(getPose()), for the game it arrives in: how it is turned
// and moves ("entity.getKnownMovement()": a player's is what its client last said), and how large it is as it goes.
void Game::describe_arrival(u32 row, Arrival& a) const {
    a.yaw = ents_.yaw[row], a.pitch = ents_.pitch[row];
    if (row < players_.size()) {
        const Player& p = players_[row];
        a.vx = p.known[0], a.vy = p.known[1], a.vz = p.known[2];
    } else {
        a.vx = ents_.vx[row], a.vy = ents_.vy[row], a.vz = ents_.vz[row];
    }
    const PoseSize size = size_of(row);
    a.width = size.width, a.height = size.height;
}

// Entity.teleportTo(level, x, y, z, relatives, yRot, xRot) as TeleportCommand.performTeleport calls it, of
// what is no player, into another dimension: where it will be, how it will be turned and how it will move is
// worked out here, where its angles and its speed are (PositionMoveRotation.calculateAbsolute) - `relatives`
// holds no part of the place (TeleportCommand.getRelatives: of another dimension, none).
// What performTeleport does behind it - "victim.setDeltaMovement(victim.getDeltaMovement().multiply(1, 0, 1));
// victim.setOnGround(true)", and turning it to face something - it does to `victim`, which is the entity that
// was removed: the new one, in the other level, keeps the fall the transition left it and stands as its tag says.
bool Game::teleport_entity_across(u32 row, u32 dimension, double x, double y, double z, u32 relatives, float yaw, float pitch) {
    Arrival a;
    a.kind = Arrival::kExact;
    a.x = x, a.y = y, a.z = z;
    a.relatives = relatives;
    a.told_yaw = wrap_degrees(relatives & kRelYRot ? yaw - ents_.yaw[row] : yaw);
    a.told_pitch = wrap_degrees(relatives & kRelXRot ? pitch - ents_.pitch[row] : pitch);
    a.yaw = (relatives & kRelYRot ? ents_.yaw[row] : 0.0f) + a.told_yaw;
    a.pitch = std::clamp((relatives & kRelXRot ? ents_.pitch[row] : 0.0f) + a.told_pitch, -90.0f, 90.0f);
    a.vx = relatives & kRelDeltaX ? ents_.vx[row] : 0.0;
    a.vy = relatives & kRelDeltaY ? ents_.vy[row] : 0.0;
    a.vz = relatives & kRelDeltaZ ? ents_.vz[row] : 0.0;
    return cross_entity(row, dimension, a);
}

// What left in this loop is the hub's to hand on - with the loop's other mail, so that it is there in the next.
void Game::mail_crossers() {
    for (; UNLIKELY(crossing_to_ != 0); crossing_to_ &= crossing_to_ - 1)
        box_.send(kHub, MailKind::kCross, {}, std::move(crossing_[std::countr_zero(crossing_to_)]));
}

// Those of this loop that go to that dimension; null: their records are of another version than these.
Crossers* Game::crossers_to(u32 dimension, u8 version) {
    const u32 to = owner_of_dimension(dimension);
    std::unique_ptr<Crossers>& going = crossing_[to];
    if (!going) {
        going = std::make_unique<Crossers>();
        going->version = version;
        going->to = to;
        crossing_to_ |= 1u << to;
    }
    return going->version == version ? going.get() : nullptr;
}

// ---------------------------------------------------------------------------- arriving

void Game::take_crossers(std::unique_ptr<Crossers> came) {
    for (Crossers::One& one : came->list) came_across_.push_back({std::move(one), came->version});
}

// The chunks that hold the blocks from (x0, z0) to (x1, z1) are in the world - `open`: and tick, which is what a
// chunk must do before a block of it is changed (lit, its neighbours about it: world::Dimension::promote_around
// lets one tick when the five by five about it are there). Those that are not are asked for - or, `at_once`,
// read here and now (a server that stops has no later loop).
bool Game::chunks_here(i32 x0, i32 z0, i32 x1, i32 z1, bool at_once, bool open) {
    bool ready = true;
    for (i32 cz = z0 >> 4; cz <= z1 >> 4; ++cz) {
        for (i32 cx = x0 >> 4; cx <= x1 >> 4; ++cx) {
            const world::Chunk* c = world_.find(cx, cz);
            if (c && (c->ticking || !open)) continue;
            if (at_once) {
                if (open)
                    world_.ticking(cx, cz);
                else
                    world_.load(cx, cz);
                continue;
            }
            ready = false;
            const i32 about = open ? 2 : 0;
            for (i32 dz = -about; dz <= about; ++dz)
                for (i32 dx = -about; dx <= about; ++dx)
                    if (!world_.find(cx + dx, cz + dz)) world_.request(cx + dx, cz + dz);
        }
    }
    if (at_once) pump_chunks(0);  // (what the chunks hold of the game's is read: they are written whole again)
    return ready;
}

// PositionMoveRotation.calculateAbsolute, of a transition whose place is absolute: how what arrives is turned
// and moves where it stands - `yaw` and `pitch` are the transition's, `relatives` says which of them, and of its
// speed, are against what it had (Coming). The speed a transition gives is none in every one there is.
void Game::settle_motion(const Coming& who, float yaw, float pitch, u32 relatives, Placed& out) {
    out.told_yaw = yaw, out.told_pitch = pitch, out.relatives = relatives;
    out.yaw = (relatives & kRelYRot ? who.yaw : 0.0f) + yaw;
    out.pitch = std::clamp((relatives & kRelXRot ? who.pitch : 0.0f) + pitch, -90.0f, 90.0f);
    double v[3] = {who.vx, who.vy, who.vz};
    if (relatives & kRelRotateDelta) {
        // "rotatedCurrentMovement.xRot((float)Math.toRadians(diffXRot)).yRot((float)Math.toRadians(diffYRot))"
        const float about_x = static_cast<float>(static_cast<double>(who.pitch - out.pitch) * 0.017453292519943295);
        const float about_y = static_cast<float>(static_cast<double>(who.yaw - out.yaw) * 0.017453292519943295);
        // Vec3.xRot(a): (x, y cos + z sin, z cos - y sin); Vec3.yRot(a): (x cos + z sin, y, z cos - x sin).
        float cos = phys::mth_cos(static_cast<double>(about_x)), sin = phys::mth_sin(static_cast<double>(about_x));
        const double y1 = v[1] * static_cast<double>(cos) + v[2] * static_cast<double>(sin);
        const double z1 = v[2] * static_cast<double>(cos) - v[1] * static_cast<double>(sin);
        cos = phys::mth_cos(static_cast<double>(about_y)), sin = phys::mth_sin(static_cast<double>(about_y));
        const double x2 = v[0] * static_cast<double>(cos) + z1 * static_cast<double>(sin);
        const double z2 = z1 * static_cast<double>(cos) - v[0] * static_cast<double>(sin);
        v[0] = x2, v[1] = y1, v[2] = z2;
    }
    out.vx = relatives & kRelDeltaX ? v[0] : 0.0;
    out.vy = relatives & kRelDeltaY ? v[1] : 0.0;
    out.vz = relatives & kRelDeltaZ ? v[2] : 0.0;
    out.keep_ground = true;
}

// Where an arrival will stand, and how. What needs a look at the world waits until the chunks it looks at are
// here (kWaits: asked again with the next loop); what cannot be placed at all goes back (kBounces); a player
// whose place turned out to be in yet another dimension goes on (kGoesOn: `out.on` says where, and how).
Game::Found Game::find_place(Arrival& a, const Coming& who, bool at_once, Placed& out) {
    constexpr u32 kDelta = kRelDeltaX | kRelDeltaY | kRelDeltaZ | kRelRotateDelta, kRotation = kRelYRot | kRelXRot;
    out = {};
    switch (a.kind) {
        case Arrival::kExact: {
            // (An entity whose chunk is not in the world would be nobody's to keep: it waits for it.)
            const i32 bx = floor_int(a.x), bz = floor_int(a.z);
            if (!who.player && !chunks_here(bx, bz, bx, bz, at_once)) return Found::kWaits;
            out.x = a.x, out.y = a.y, out.z = a.z, out.vx = a.vx, out.vy = a.vy, out.vz = a.vz;
            out.yaw = a.yaw, out.pitch = a.pitch, out.on_ground = a.on_ground, out.keep_ground = !who.player;
            out.told_yaw = a.told_yaw, out.told_pitch = a.told_pitch, out.relatives = a.relatives;
            return Found::kPlaced;
        }
        case Arrival::kBounce:
            // Where it left, as it left: what its record - a player's file - says.
            if (!who.player && !chunks_here(floor_int(a.x), floor_int(a.z), floor_int(a.x), floor_int(a.z), at_once))
                return Found::kWaits;
            out.as_saved = true;
            return Found::kPlaced;
        case Arrival::kNetherPortal: {
            // NetherPortalBlock.getExitPortal: the nearest portal there is, or a new one - about the place it comes to by the
            // scale of the two, held within the border of this one ("newWorldBorder.clampToBounds(...)": a block. To hold it
            // once more, as each loop that it waits does, changes nothing - unless the border has come in meanwhile).
            a.x = floor_int(world_.border().clamp_x(a.x)), a.z = floor_int(world_.border().clamp_z(a.z));
            const BlockPos approx{static_cast<i32>(a.x), static_cast<i32>(a.y), static_cast<i32>(a.z)};
            BlockPos exit{};
            Rectangle area;
            bool waits = false;
            if (find_portal(approx, at_once, exit, waits)) {
                const world::BlockState state = world_.block(exit.x, exit.y, exit.z);
                const u8 lies = portal_axis(state);
                if (!chunks_here(exit.x - (lies == 0 ? 21 : 0), exit.z - (lies == 0 ? 0 : 21), exit.x + (lies == 0 ? 21 : 0),
                                 exit.z + (lies == 0 ? 0 : 21), at_once))
                    return Found::kWaits;
                area = largest_rectangle(exit, lies, state);
                out.ticket_at = exit;  // "PLAY_PORTAL_SOUND.then(e -> e.placePortalTicket(pos))"
            } else if (waits) {
                return Found::kWaits;
            } else {
                // ("if (entity.isSpectator()) return null": a spectator is in no block, and no portal took it.)
                // createPortal looks sixteen blocks about the place, and a frame's width further. Which of those
                // chunks the world held when it came is asked once, before any is asked for.
                if (!a.looked) {
                    a.looked = true;
                    const i32 cx0 = (approx.x - 18) >> 4, cz0 = (approx.z - 18) >> 4;
                    for (i32 dz = 0; dz < 4; ++dz)
                        for (i32 dx = 0; dx < 4; ++dx)
                            if (chunk_held(cx0 + dx, cz0 + dz)) a.had |= static_cast<u16>(1u << (dz * 4 + dx));
                }
                if (!chunks_here(approx.x - 19, approx.z - 19, approx.x + 19, approx.z + 19, at_once, true)) return Found::kWaits;
                if (!create_portal(approx, a.axis, a.had, area)) {
                    LOG_ERROR("Unable to create a portal, likely target out of worldborder");
                    return Found::kBounces;
                }
                out.ticket_here = true;  // "PLAY_PORTAL_SOUND.then(PLACE_PORTAL_TICKET)": where it stands
            }
            // createDimensionTransition(newLevel, exitPortal, axis, offset, entity, post)
            const world::BlockState corner = world_.block(area.corner.x, area.corner.y, area.corner.z);
            const u8 lies = is_nether_portal(corner) ? portal_axis(corner) : 0;  // "getOptionalValue(HORIZONTAL_AXIS).orElse(X)"
            const double width = area.width, height = area.height;
            const float output_rotation = a.axis == lies ? 0.0f : 90.0f;
            const double right = static_cast<double>(who.width) / 2.0 + (width - static_cast<double>(who.width)) * a.offset[0];
            const double up = (height - static_cast<double>(who.height)) * a.offset[1];
            const double forward = 0.5 + a.offset[2];
            double pos[3] = {static_cast<double>(area.corner.x) + (lies == 0 ? right : forward),
                             static_cast<double>(area.corner.y) + up,
                             static_cast<double>(area.corner.z) + (lies == 0 ? forward : right)};
            collision_free_position(pos, who.width, who.height);
            out.x = pos[0], out.y = pos[1], out.z = pos[2];
            settle_motion(who, output_rotation, 0.0f, kDelta | kRotation, out);
            out.sound = out.ticket = true;
            return Found::kPlaced;
        }
        case Arrival::kEndPortal: {
            // EndPortalBlock.getPortalDestination, into the end: the platform under ServerLevel.END_SPAWN_POINT
            // (100, 50, 0), facing west; "if (entity instanceof ServerPlayer) spawnPos = spawnPos.subtract(0, 1, 0)".
            if (!chunks_here(98, -2, 102, 2, at_once, true)) return Found::kWaits;
            // "if (!entity.isSpectator()) createEndPlatform(newLevel, BlockPos.containing(spawnPos).below(), true)"
            if (LIKELY(!who.spectator)) create_end_platform({100, 49, 0});
            out.x = 100.5, out.y = who.player ? 49.0 : 50.0, out.z = 0.5;
            settle_motion(who, 90.0f, 0.0f, kDelta | kRelXRot,
                          out);  // Direction.WEST.toYRot(); "Relative.union(DELTA, Set.of(X_ROT))"
            out.sound = out.ticket = out.ticket_here = true;
            return Found::kPlaced;
        }
        case Arrival::kWorldSpawn: {
            // ...out of it, what is no player: "Vec3.atBottomCenterOf(entity.adjustSpawnLocation(newLevel,
            // respawnData.pos()))" - on top of what stands at the world's spawn (Entity.adjustSpawnLocation:
            // MOTION_BLOCKING_NO_LEAVES) - turned by what the spawn says ("Relative.union(DELTA, ROTATION)").
            const i32 sx = spawn_now().x, sz = spawn_now().z;
            if (!chunks_here(sx, sz, sx, sz, at_once)) return Found::kWaits;
            const world::Chunk* c = world_.find(sx >> 4, sz >> 4);
            const u32 top = c ? c->motion_blocking_no_leaves_at(static_cast<u32>(sx & 15) + static_cast<u32>(sz & 15) * 16) : 0;
            out.x = sx + 0.5, out.y = world_.min_y() + static_cast<i32>(top), out.z = sz + 0.5;
            settle_motion(who, world_spawn_.yaw, world_spawn_.pitch, kDelta | kRotation, out);
            out.sound = out.ticket = out.ticket_here = true;
            return Found::kPlaced;
        }
        case Arrival::kHome:
        case Arrival::kHomeMissing: {
            // ...and a player: ServerPlayer.findRespawnPositionAndUseSpawnBlock(false, DO_NOTHING) - its own place
            // to come back to, with nothing of it used up; where that is none (TeleportTransition.missingRespawnBlock)
            // or it has none (createDefault), where a newcomer stands - which may be in yet another dimension.
            const u32 spawn_dimension = there_.has(world_spawn_.dimension) ? world_spawn_.dimension : kOverworldDimension;
            bool missing = a.kind == Arrival::kHomeMissing;
            // ServerLevel.isAllowedToEnterPortal(transition.newLevel()), of the level its place turns out to be in: without the
            // game rule nobody comes into the nether, not home either. It goes back to where it stood in the portal.
            const auto shut = [&](u32 dimension) { return UNLIKELY(!enters_nether_) && dimension == kNetherDimension; };
            if (!missing && who.respawn && who.respawn->set && who.respawn->dimension == dimension_) {
                if (!respawn_chunks_ready(who.respawn->pos)) return Found::kWaits;
                double place[3];
                float yaw = 0, pitch = 0;
                if (find_respawn_place(*who.respawn, false, place, yaw, pitch)) {
                    if (shut(dimension_)) return Found::kBounces;
                    out.x = place[0], out.y = place[1], out.z = place[2];
                    out.yaw = out.told_yaw = yaw, out.pitch = out.told_pitch = pitch;
                    out.keep_ground = true;
                    return Found::kPlaced;
                }
                missing = true;
            }
            if (shut(spawn_dimension)) return Found::kBounces;
            if (spawn_dimension != dimension_) {
                out.on = spawn_dimension;
                out.on_kind = missing ? Arrival::kHomeMissing : Arrival::kHome;
                return Found::kGoesOn;
            }
            double place[3];
            if (!find_spawn_place(a.search, spawn_now(), place)) {
                if (missing) a.kind = Arrival::kHomeMissing;  // (its own place is not looked at again)
                return Found::kWaits;
            }
            out.x = place[0], out.y = place[1], out.z = place[2];
            out.yaw = out.told_yaw = world_spawn_.yaw, out.pitch = out.told_pitch = world_spawn_.pitch;
            out.keep_ground = true;
            out.missing_respawn = missing;
            return Found::kPlaced;
        }
        case Arrival::kGateway: {
            BlockPos to{static_cast<i32>(a.x), static_cast<i32>(a.y), static_cast<i32>(a.z)};
            if (a.axis == 0) {
                // TheEndGatewayBlockEntity.findExitPosition: "findTallestBlock(level, exitPortal.offset(0, 2, 0), 5,
                // false).above()" - of the columns within five blocks, the exit's own left out, the highest block
                // that is whole and no bedrock; where there is none, two blocks over the exit.
                if (!chunks_here(to.x - 5, to.z - 5, to.x + 5, to.z + 5, at_once)) return Found::kWaits;
                const BlockPos tallest = tallest_block({to.x, to.y + 2, to.z}, 5, false);  // server/end/gateways.cpp
                to = {tallest.x, tallest.y + 1, tallest.z};
            }
            // (What is moved into a chunk that is not in the world would be nobody's to keep: it waits for it.)
            if (!chunks_here(to.x, to.z, to.x, to.z, at_once)) return Found::kWaits;
            out.x = to.x + 0.5, out.y = to.y, out.z = to.z + 0.5;  // Vec3.atBottomCenterOf
            // "new TeleportTransition(currentLevel, teleportPosition, Vec3.ZERO, 0.0F, 0.0F, Relative.union(DELTA,
            // ROTATION), PLACE_PORTAL_TICKET)" - of a thrown pearl "Set.of()": it is still there, and falls. (Who
            // threw it is brought to where it lands then, as by any pearl.)
            settle_motion(who, 0.0f, 0.0f, who.pearl ? 0 : kDelta | kRotation, out);
            out.ticket = out.ticket_here = true;
            return Found::kPlaced;
        }
        default: return Found::kBounces;
    }
}

// What an arrival says of who comes (Arrival: how it was turned, how it moved and how large it was where it left).
Game::Coming Game::coming(const Arrival& a, bool player, const Player::Respawn* respawn) {
    Coming who;
    who.player = player;
    who.width = a.width, who.height = a.height;
    who.yaw = a.yaw, who.pitch = a.pitch, who.vx = a.vx, who.vy = a.vy, who.vz = a.vz;
    who.respawn = respawn;
    return who;
}

// ...and those among the keys the classes of a mob read for themselves (their entries' "times": a villager's `LastRestock` and
// `LastGossipDecay`; nought is never). (What a zombie villager keeps of the villager it was - entity::Cold::unread - has none.)
void rebase_saved(std::vector<u8>& saved, i64 ahead) {
    nbt::Doc doc;
    if (LIKELY(saved.empty()) || doc.parse(saved, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
    base::ByteBuf times;
    nbt::Writer w(times);
    w.root(nbt::kCompound);
    const auto moved = [&](nbt::Tag at, std::string_view key) {
        if (at.numeric() && at.as_long() > 0) w.put_long(key, rebased(at.as_long(), ahead, 1));
    };
    for (const std::string_view key : proto::gen::mobs::kSavedTimes) moved(doc.root().get(key), key);
    // ...and in which tick a mob that listens heard what it takes next (VibrationSelector: an allay, a warden): one that is still
    // to come would leave it deaf until then.
    if (const nbt::Tag tick = doc.root().get("listener").get("selector").get("tick"); tick.numeric() && tick.as_long() > 0) {
        w.begin_compound("listener");
        w.begin_compound("selector");
        moved(tick, "tick");
        w.end_compound();
        w.end_compound();
    }
    w.end_compound();
    nbt::Doc over;
    if (over.parse({times.data, times.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
    base::ByteBuf merged;
    nbt::Writer(merged).root(nbt::kCompound);
    nbt::merge(doc.root(), over.root(), merged);
    saved.assign(merged.data, merged.data + merged.len);
}

// The game times in what a record says of its entity, moved to this game's clock, which is `ahead` of the one of the game
// that wrote it. Every dimension counts its own, where vanilla's levels read one number; what such a time means is how
// long ago, or how long yet - as of a player (rebase, server/travel.cpp). (What is counted down stands as it stood.)
void Game::rebase(EntityTag& tag, i64 ahead) {
    rebase_saved(tag.own_keys, ahead);
    // What its Brain remembers of when (LAST_SLEPT, LAST_WOKEN: a villager's).
    for (SavedMemory& m : tag.memories)
        if (proto::gen::mobs::kMemoryValue[m.memory] == proto::gen::mobs::kValueTime && m.value > 0)
            m.value = rebased(m.value, ahead, 1);
    // Camel's "LastPoseTick": since when it stands or - below nought - lies. Nought is one that has stood since the world
    // began, and it has here too; one that has lain for longer than this game has run lies since its first tick.
    if (const i64 last = tag.cold.last_pose_tick; last > 0)
        tag.cold.last_pose_tick = rebased(last, ahead, 0);
    else if (last < 0)
        tag.cold.last_pose_tick = -rebased(last == INT64_MIN ? INT64_MAX : -last, ahead, 1);
    // NeutralMob's "anger_end_time": an anger that is over stays over. (0 and -1 are no time: it is angry at nobody.)
    if (tag.anger_end > 0) tag.anger_end = rebased(tag.anger_end, ahead, 0);
}

// Those that came are made entities of this world, each where its arrival says - when that is known.
// `at_once`: the server stops, and what waits is placed now.
void Game::place_crossers(bool at_once) {
    std::vector<CameAcross> came;
    came.swap(came_across_);
    for (CameAcross& c : came) {
        const Coming who = coming(c.one.arrival, false, nullptr);
        Placed at;
        const Found found = find_place(c.one.arrival, who, at_once, at);
        if (found == Found::kWaits) {
            came_across_.push_back(std::move(c));
            continue;
        }
        if (c.one.record.empty()) continue;  // (nobody: open_other_side)
        if (found == Found::kBounces) {
            // Back the way it came, as it left - or, where that game ticks no more, it stays here, at the place it
            // left there: it is not lost.
            const u32 from = c.one.arrival.from;
            if (c.one.arrival.kind != Arrival::kBounce && from != dimension_ && !game_stands(from) && !at_once) {
                if (Crossers* const going = crossers_to(from, c.version)) {
                    c.one.arrival.kind = Arrival::kBounce;
                    c.one.arrival.from = static_cast<u8>(dimension_);
                    going->list.push_back(std::move(c.one));
                    continue;
                }
            }
            at.as_saved = true;
        }
        Reader r(c.one.record.data(), c.one.record.size());
        u32 slot = kNone;
        // (What a bounce brings back is of this game's own clock: it never left.)
        const i64 ahead = c.one.arrival.kind == Arrival::kBounce ? 0 : static_cast<i64>(time_ - c.one.time);
        if (!read_group(r, record::Of{c.version}, at.as_saved ? nullptr : &at, slot, ahead))
            LOG_ERROR("an entity came from another dimension and the world is full: lost");
        if (slot == kNone) continue;
        const u32 row = ents_.by_slot(slot);
        after_arrival(row, at);  // (its cooldown came with its tag, and counts on: apply_entity_tag)
    }
}

// TeleportTransition.postTeleportTransition, once what came stands: PLAY_PORTAL_SOUND - "if (entity instanceof
// ServerPlayer player) player.connection.send(new ClientboundLevelEventPacket(1032, BlockPos.ZERO, 0, false))" -
// and the portal's ticket, about the portal's block or about where it stands (PLACE_PORTAL_TICKET).
void Game::after_arrival(u32 row, const Placed& at) {
    if (at.sound && row < players_.size()) send(row, cb::LevelEvent{1032, 0, 0, 0, 0, false});
    if (!at.ticket) return;
    const i32 bx = at.ticket_here ? floor_int(ents_.x[row]) : at.ticket_at.x,
              bz = at.ticket_here ? floor_int(ents_.z[row]) : at.ticket_at.z;
    place_portal_ticket(bx >> 4, bz >> 4);
}

// ---------------------------------------------------------------------------- portals: who is in one

// Entity.setPortalCooldown: "portalCooldown = getDimensionChangingDelay()" - ten ticks of a player and of what is ridden on
// wheels or in a hull, two of what flies, three hundred of anything else - which is Entity's own, that asks its first passenger
// where that is a player.
void Game::set_portal_cooldown(u32 row) {
    constexpr i32 kEntitys = 300;
    i32 delay = entity_type::kInfo[ents_.type[row]].portal_delay;
    if (const u32 first = first_passenger(row); UNLIKELY(first < players_.size()) && delay == kEntitys)
        delay = entity_type::kInfo[entity_type::kPlayer].portal_delay;
    ents_.make_cold(row).portal_cooldown = delay;
    watch_portal(row);
}

i32 Game::portal_cooldown(u32 row) const {
    const entity::Cold* c = ents_.cold(row);
    return c ? c->portal_cooldown : 0;
}

const Game::InPortal* Game::in_portal(u32 row) const {
    const u32 slot = ents_.slot[row], i = slot < portal_at_.size() ? portal_at_[slot] : kNone;
    return i != kNone && in_portal_[i].who == ents_.handle(row) ? &in_portal_[i] : nullptr;
}

// It has a cooldown or a portal's process to count: handle_portal runs for it from here on.
Game::InPortal& Game::watch_portal(u32 row) {
    if (InPortal* st = in_portal(row)) return *st;
    const u32 slot = ents_.slot[row];
    if (slot >= portal_at_.size()) portal_at_.resize(std::max(slot + 1, ents_.slot_count()), kNone);
    // (Whoever had the slot before and is gone may be in the list yet: it finds itself no more, and is dropped as the
    // list is walked.)
    portal_at_[slot] = static_cast<u32>(in_portal_.size());
    portal_players_ += slot < ents_.seats();
    InPortal& st = in_portal_.emplace_back();
    st.who = ents_.handle(row);
    return st;
}

// ...and has none any more, or is gone: the last of the list takes its place there.
void Game::drop_portal(u32 i) {
    const auto place = [&](u32 of) -> u32& { return portal_at_[static_cast<u32>(in_portal_[of].who) & entity::kMaxEntities]; };
    const u32 last = static_cast<u32>(in_portal_.size()) - 1;
    portal_players_ -= (static_cast<u32>(in_portal_[i].who) & entity::kMaxEntities) < ents_.seats();
    if (place(i) == i) place(i) = kNone;  // (else its slot is another's by now, which has a place of its own)
    if (i != last) {
        if (place(last) == last) place(last) = i;
        in_portal_[i] = in_portal_[last];
    }
    in_portal_.pop_back();
}

// Entity.setAsInsidePortal(portal, pos): the entity in `row` had its box in a block of a portal of `kind` at
// `pos` this tick. (What the entity itself must be to use one - Entity.canUsePortal - is asked here, not by
// the block; and so is what EndPortalBlock.entityInside does first with a player in the end.)
void Game::set_inside_portal(u32 row, PortalKind kind, proto::BlockPos pos) {
    if (!can_use_portal(row)) return;
    // EndPortalBlock.entityInside: "level.dimension() == Level.END && entity instanceof ServerPlayer player &&
    // !player.seenCredits": the credits, and not the portal.
    if (kind == PortalKind::kEnd && row < players_.size() && dimension_ == kEndDimension && !players_[row].seen_credits)
        return show_end_credits(row);
    if (portal_cooldown(row) > 0) {  // "if (isOnPortalCooldown()) { setPortalCooldown(); return; }"
        set_portal_cooldown(row);
    } else {
        InPortal& st = watch_portal(row);
        if (!st.process || st.kind != kind) {  // a new PortalProcessor(portal, pos)
            st.process = true, st.kind = kind, st.entry = pos, st.time = 0, st.inside = true;
        } else if (!st.inside) {
            st.entry = pos;
            st.inside = true;
        }
    }
    // EndGatewayBlock.entityInside, behind setAsInsidePortal - whatever that did: "TheEndGatewayBlockEntity.
    // triggerCooldown(level, pos, state, endGatewayBlockEntity)" (server/blocks/portal_blocks.cpp).
    if (kind == PortalKind::kGateway)
        trigger_cooldown(pos, {phys_scratch_.walk_ends[0], phys_scratch_.walk_ends[1], phys_scratch_.walk_ends[2]});
}

// Entity.canUsePortal(false): "(ignorePassenger || !isPassenger()) && isAlive()" - who rides goes where that goes - and
// LivingEntity's: "super.canUsePortal(ignorePassenger) && !isSleeping()". An EnderDragon's is "return false". (Who else answers
// for itself: gen.CAN_USE_PORTAL. A player that is out of the level - dead, or on its way to another dimension - is in no block.)
bool Game::can_use_portal(u32 row) const {
    if (row < players_.size() && ((ents_.flags[row] & entity::flag::kGone) || players_[row].dead)) return false;
    if (UNLIKELY(ents_.type[row] == entity_type::kEnderDragon || ents_.type[row] == entity_type::kWither)) return false;
    if (UNLIKELY(ents_.type[row] == entity_type::kFishingBobber)) return false;  // FishingHook.canUsePortal: "return false"
    // Creaking.canUsePortal: "!isHeartBound() && super.canUsePortal(ignorePassenger)"
    return alive(row) && !sleeping(row) && !is_passenger(row) && !heart_bound(row);
}

// Portal.getPortalTransitionTime: NetherPortalBlock's - a player waits for as long as the rule of its game mode
// says (players_nether_portal_creative_delay, if "player.getAbilities().invulnerable", or .._default_delay), anything else
// not at all; the other two portals have the interface's 0.
i32 Game::portal_transition_time(u32 row, PortalKind kind) const {
    if (kind != PortalKind::kNether || row >= players_.size()) return 0;
    return players_[row].abilities().flags & Abilities::kInvulnerable ? portal_delay_creative_ : portal_delay_;
}

// Entity.handlePortal, of the one at `i` in the list: its cooldown, then the portal it is in. True: that takes it.
bool Game::handle_portal(u32 i) {
    // (What it does may add to the list, and take the entity out of the world: by copy.)
    InPortal st = in_portal_[i];
    const u32 row = ents_.resolve(st.who);
    // processPortalCooldown - a player's: "if (!isChangingDimension) super.processPortalCooldown()", so what it came with
    // counts from when its client has answered for where it is.
    if (const i32 left = portal_cooldown(row); left > 0 && !(row < players_.size() && players_[row].changing_dimension))
        ents_.make_cold(row).portal_cooldown = left - 1;
    bool goes = false;
    if (st.process) {
        // PortalProcessor.processPortalTeleportation(level, entity, canUsePortal(false)): "portalTime++ >=
        // getPortalTransitionTime(level, entity)" - of the count as it was, so that of eighty ticks the eighty-first takes a
        // player, and of none the first.
        if (st.inside) {
            st.inside = false;
            goes = can_use_portal(row) && st.time++ >= portal_transition_time(row, st.kind);
        } else {
            st.time = std::max(st.time - 4, 0);  // decayTick
        }
        if (!goes && st.time <= 0) st.process = false;  // "else if (portalProcess.hasExpired()) portalProcess = null"
    }
    in_portal_[i] = st;
    if (goes) {
        set_portal_cooldown(row);
        go_through_portal(row, st);
        return true;
    }
    if (!st.process && !st.waits && portal_cooldown(row) <= 0) drop_portal(i);
    return false;
}

// ...of everything that has a cooldown or a process: a player's with its own tick (`players`), the others' with the
// entities', at the head of the pass (Entity.baseTick begins with it) - but for what flies and what falls, which have it in
// the middle of their tick (by_portal), and an end crystal, which has it behind what the blocks do to it.
void Game::handle_portals(bool players, bool stands) {
    for (u32 i = 0; i < in_portal_.size();) {
        const entity::Handle who = in_portal_[i].who;
        const u32 slot = static_cast<u32>(who) & entity::kMaxEntities;
        if ((slot < ents_.seats()) != players) {
            ++i;
            continue;
        }
        const u32 row = ents_.resolve(who);
        if (row == kNone) {
            drop_portal(i);
            continue;
        }
        // (A player that a command has just sent on is out of this level: its next tick is the other one's. And one that a
        // portal moves within this one is there already, in vanilla: nothing of this counts until it is here too.)
        // Nor does anything of what is no player count where its chunk does not tick: it has no tick there (passed_by).
        const u8 kind = slot < movers_.size() ? movers_[slot].kind : u8{gen::physics::kMoverNone};
        // (`stands`: the game does, and only what a player sits on ticks: ticks_frozen.)
        const bool waits = in_portal_[i].waits ||
                           (players ? (dirty_[row] & kLeaving) != 0
                                    : kind == gen::physics::kMoverShot || kind == gen::physics::kMoverFallingBlock ||
                                          kind == kMoverCrystal || (stands && !ticks_frozen(row)) || !ticks_where_it_is(row));
        if (!waits) handle_portal(i);
        // (Wherever it is now - here, on its way, or in the list no more - that is walked on by who it holds.)
        if (i < in_portal_.size() && in_portal_[i].who == who) ++i;
    }
}

// ...of what flies, where its tick has it: behind the way it went and what the blocks there did to it, and ahead of what it
// hit at the end of that (ThrowableProjectile.tick and AbstractHurtingProjectile.tick: "applyEffectsFromBlocks();
// super.tick()"; AbstractArrow.stepMoveAndHit and ShulkerBullet.tick, of one that is `inside` a portal in this tick - their
// base tick's comes at the end of an arrow's, at the head of a bullet's) - and of a falling block (server/blocks/falling.cpp),
// ahead of its landing. True: it is not here any more, or it waits for a portal of this very dimension to put it where that
// leads (arrive_here) - and either way it has hit nothing on this side. What else its tick does, one that waits has had: in
// vanilla it is there by now, and goes on.
bool Game::by_portal(u32 slot, bool inside) {
    const InPortal* st = in_portal(ents_.by_slot(slot));
    if (LIKELY(!st) || (inside && !st->inside)) return false;
    const entity::Handle who = st->who;
    if (!handle_portal(static_cast<u32>(st - in_portal_.data()))) return false;
    const u32 row = ents_.resolve(who);
    return row == kNone || waits_for_exit(row);
}

// Entity.canTeleport: out of the end and into the overworld nothing goes that a player sits on who has not seen the credits: it
// stays where it is with whoever is on it, until that player gets off and goes through alone. And ThrownEnderpearl's: a pearl
// goes there only if the player who threw it has seen the credits ("this.getOwner() instanceof ServerPlayer player":
// "super.canTeleport(from, to) && player.seenCredits") - it would fetch them home without. One that may not stays, and lands on
// this side: in the portal, and there they are shown.
// ("getOwner()" finds a player in whichever dimension it is; one that is in no level - its death is over, or it reads the
// credits - is nobody, and then nobody is asked.)
bool Game::can_teleport(u32 row, u32 to) {
    if (dimension_ != kEndDimension || to != kOverworldDimension) return true;
    const u32 slot = ents_.slot[row];
    if (UNLIKELY(ents_.mounted(row)))
        for (const u32 who : ents_.riding.passengers(slot))
            if (const u32 pi = ents_.by_slot(who); pi < players_.size() && !players_[pi].seen_credits) return false;
    if (LIKELY(ents_.type[row] != entity_type::kEnderPearl)) return true;
    if (const u32 owner = shot_owner(slot); owner != kNone) return owner >= players_.size() || players_[owner].seen_credits;
    const Roster::Row* elsewhere = shots_[slot].has_owner ? others_.who(shots_[slot].owner_uuid) : nullptr;
    return !elsewhere || elsewhere->seen_credits;
}

// "TeleportTransition transition = portalProcess.getPortalDestination(level, this); if (transition != null)
// teleportToPortalDestination(level, transition)" - as far as the level it leaves can say: which dimension, and
// how it comes there (Arrival). Where it will stand is the other game's to find (find_place).
void Game::go_through_portal(u32 row, const InPortal& st) {
    const bool player = row < players_.size();
    Arrival a;
    u32 to = dimension_;
    switch (st.kind) {
        case PortalKind::kNether: {
            // NetherPortalBlock.getPortalDestination: "currentLevel.dimension() == Level.NETHER ? Level.OVERWORLD :
            // Level.NETHER".
            to = dimension_ == kNetherDimension ? kOverworldDimension : kNetherDimension;
            if (UNLIKELY(!there_.has(to))) return;  // "if (newLevel == null) return null"
            const double scale = dim_type_.coordinate_scale / type_of(kDimensions[to]).coordinate_scale;
            // "newWorldBorder.clampToBounds(entity.getX() * teleportationScale, entity.getY(), entity.getZ() *
            // teleportationScale)" - which is the border of the dimension it comes to, and so that game's to ask (find_place).
            a.kind = Arrival::kNetherPortal;
            a.x = ents_.x[row] * scale;
            a.y = floor_int(ents_.y[row]);
            a.z = ents_.z[row] * scale;
            // getDimensionTransitionFromExit: where in the portal it left by it was - of a block that is a portal
            // still; else "axis = Direction.Axis.X; offset = new Vec3(0.5, 0.0, 0.0)".
            const world::BlockState in = world_.block(st.entry.x, st.entry.y, st.entry.z);
            if (is_nether_portal(in)) {
                a.axis = portal_axis(in);
                const Rectangle area = largest_rectangle(st.entry, a.axis, in);
                Arrival size;
                describe_arrival(row, size);
                relative_portal_position(area, a.axis, row, size.width, size.height, a.offset);
                // LivingEntity.getRelativePortalPosition: "resetForwardDirectionOfRelativePortalPosition" - what
                // lives comes out in the middle of the portal's plane, however far out of it it stood. (So do a boat and a cart:
                // AbstractBoat's and AbstractMinecart's are the same.)
                if ((ents_.flags[row] & entity::flag::kLiving) || entity::is_hull(ents_.type[row])) a.offset[2] = 0.0;
            }
            break;
        }
        case PortalKind::kEnd: {
            // EndPortalBlock.getPortalDestination: out of the end to where the world's spawn is - a player to its
            // own place to come back to (findRespawnPositionAndUseSpawnBlock(false, ...)) - and into it from
            // anywhere else.
            if (dimension_ != kEndDimension) {
                to = kEndDimension;
                if (UNLIKELY(!there_.has(to))) return;  // "if (newLevel == null) return null"
                a.kind = Arrival::kEndPortal;
            } else if (player) {
                const Player& p = players_[row];
                const u32 spawn = there_.has(world_spawn_.dimension) ? world_spawn_.dimension : kOverworldDimension;
                to = p.respawn.set && there_.has(p.respawn.dimension) ? p.respawn.dimension : spawn;
                a.kind = Arrival::kHome;
            } else {
                to = there_.has(world_spawn_.dimension) ? world_spawn_.dimension : kOverworldDimension;
                a.kind = Arrival::kWorldSpawn;
            }
            break;
        }
        case PortalKind::kGateway: return go_through_gateway(row, st);
    }
    // Entity.teleportToPortalDestination: "level.isAllowedToEnterPortal(newLevel)" - the game rule
    // allow_entering_nether_using_portals, of any portal into the nether; what comes out of there comes -...
    // (Of a player's way home it is asked where its place is known, which may not be in the dimension it was in: find_place.)
    if (UNLIKELY(!enters_nether_) && to == kNetherDimension && a.kind != Arrival::kHome) {
        if (a.kind == Arrival::kNetherPortal) open_other_side(to, a);
        return;
    }
    // ..."newLevel.dimension() == level.dimension() || canTeleport(level, newLevel)" -
    // which asks about who rides it, and of a pearl about who threw it.
    if (UNLIKELY(!can_teleport(row, to))) return;
    describe_arrival(row, a);
    a.from = static_cast<u8>(dimension_);
    LOG_DEBUG("a portal of %.*s takes %s to %.*s", static_cast<int>(dim_.name.size()), dim_.name.data(),
              player ? players_[row].name.c_str() : "an entity", static_cast<int>(kDimensions[to].name.size()),
              kDimensions[to].name.data());
    if (to == dimension_) return arrive_here(row, a);
    if (player)
        mark_leaving(row, to, a);
    else
        cross_entity(row, to, a);
}

// Nobody goes, by a game rule - which is asked behind "portalProcess.getPortalDestination(level, this)": by then the portal on
// the other side has been found, or made. An arrival of nobody.
void Game::open_other_side(u32 dimension, const Arrival& a) {
    if (dimension == dimension_ || game_stands(dimension)) return;
    Crossers::One& one = crossers_to(dimension, record::kEntitiesVersion)->list.emplace_back();
    one.arrival = a;
    one.arrival.from = static_cast<u8>(dimension_);
}

// ServerPlayer.showEndCredits: out of the level, and told that the game is won - once: its client shows the
// credits and asks to come back when they are through (handleClientCommand: "if (player.wonGame)" -
// PlayerList.respawn(player, true, CHANGED_DIMENSION): on_client_command).
void Game::show_end_credits(u32 pi) {
    Player& p = players_[pi];
    if (ents_.flags[pi] & entity::flag::kGone) return;
    // "level().removePlayerImmediately(this, RemovalReason.CHANGED_DIMENSION)": as one that leaves for another
    // dimension is taken out - what its menus held is put back, whoever saw it is told that it is gone.
    if (UNLIKELY(sleeping(pi))) stop_sleep_in_bed(pi, true, true);
    stop_using(pi, true);  // (nobody hears it: showEndCredits says nothing of what it used, and who comes back is another)
    leave_push_grid(ents_.slot[pi]);
    tracker_.vanish(pi, out_.data());
    Locator::leaves(*this, pi);
    forget_near();
    close_menus_to_leave(pi);
    if (p.camera != Player::kNoCamera) set_camera(pi, pi);
    update_sleeping_player_list();
    Note note;
    note.kind = Note::kSeesCredits;
    note.who_hi = p.uuid.hi, note.who_lo = p.uuid.lo;
    send_note(note, {});
    if (!p.won_game) {
        p.won_game = true;
        send(pi, cb::GameEvent{cb::GameEvent::kWinGame, 0});
        p.seen_credits = true;
    }
}

// ---------------------------------------------------------------------------- portals: the rectangle

// BlockUtil.getLargestRectangleAround(center, axis1, 21, Direction.Axis.Y, 21, pos -> getBlockState(pos) == state):
// the largest rectangle of blocks of that very state about `center`, in the plane of `axis` (0: x, 1: z) and y.
Game::Rectangle Game::largest_rectangle(BlockPos center, u8 axis, world::BlockState state) const {
    constexpr i32 kLimit = 21;
    const auto at = [&](i32 along, i32 up) {
        return world_.block(center.x + (axis == 0 ? along : 0), center.y + up, center.z + (axis == 0 ? 0 : along)) == state;
    };
    // getLimit: how far the test holds from a block, in one direction, the block itself not counted.
    const auto limit = [&](i32 along, i32 up, i32 step_along, i32 step_up, i32 most) {
        i32 n = 0;
        while (n < most && at(along + step_along * (n + 1), up + step_up * (n + 1))) ++n;
        return n;
    };
    struct Bounds {
        i32 min, max;
    };
    const i32 negative1 = limit(0, 0, -1, 0, kLimit), positive1 = limit(0, 0, 1, 0, kLimit);
    const i32 center1 = negative1;
    Bounds by_axis1[2 * kLimit + 1];
    const i32 columns_n = center1 + 1 + positive1;
    by_axis1[center1] = {limit(0, 0, 0, -1, kLimit), limit(0, 0, 0, 1, kLimit)};
    const i32 center2 = by_axis1[center1].min;
    for (i32 i = 1; i <= negative1; ++i) {
        const Bounds last = by_axis1[center1 - (i - 1)];
        by_axis1[center1 - i] = {limit(-i, 0, 0, -1, last.min), limit(-i, 0, 0, 1, last.max)};
    }
    for (i32 i = 1; i <= positive1; ++i) {
        const Bounds last = by_axis1[center1 + i - 1];
        by_axis1[center1 + i] = {limit(i, 0, 0, -1, last.min), limit(i, 0, 0, 1, last.max)};
    }
    i32 min1 = 0, min2 = 0, size1 = 0, size2 = 0;
    i32 columns[2 * kLimit + 1];
    for (i32 i2 = center2; i2 >= 0; --i2) {
        for (i32 i1 = 0; i1 < columns_n; ++i1) {
            const i32 lo = center2 - by_axis1[i1].min, hi = center2 + by_axis1[i1].max;
            columns[i1] = i2 >= lo && i2 <= hi ? hi + 1 - i2 : 0;
        }
        // getMaxRectangleLocation: the largest rectangle under a histogram, the first of the largest.
        i32 max_start = 0, max_end = 0, max_height = 0;
        i32 stack[2 * kLimit + 2], top = 0;
        stack[top++] = 0;
        for (i32 column = 1; column <= columns_n; ++column) {
            const i32 height = column == columns_n ? 0 : columns[column];
            while (top > 0) {
                const i32 stack_height = columns[stack[top - 1]];
                if (height >= stack_height) {
                    stack[top++] = column;
                    break;
                }
                --top;
                const i32 start = top == 0 ? 0 : stack[top - 1] + 1;
                if (stack_height * (column - start) > max_height * (max_end - max_start)) {
                    max_end = column;
                    max_start = start;
                    max_height = stack_height;
                }
            }
            if (top == 0) stack[top++] = column;
        }
        const i32 new1 = max_end - max_start, new2 = max_height;
        if (new1 * new2 > size1 * size2) {
            min1 = max_start;
            min2 = i2;
            size1 = new1;
            size2 = new2;
        }
    }
    Rectangle r;
    const i32 along = min1 - center1;
    r.corner = {center.x + (axis == 0 ? along : 0), center.y + (min2 - center2), center.z + (axis == 0 ? 0 : along)};
    r.width = size1, r.height = size2;
    return r;
}

// Entity.getRelativePortalPosition -> PortalShape.getRelativePosition: where in the portal's rectangle it stands -
// a part of its width and of its height that it has room to be at (0 to 1), and how far out of its plane.
void Game::relative_portal_position(const Rectangle& area, u8 axis, u32 row, float entity_width, float entity_height,
                                    double out[3]) const {
    const double width = static_cast<double>(area.width) - static_cast<double>(entity_width);
    const double height = static_cast<double>(area.height) - static_cast<double>(entity_height);
    const double along = axis == 0 ? ents_.x[row] : ents_.z[row], across = axis == 0 ? ents_.z[row] : ents_.x[row];
    const i32 corner_along = axis == 0 ? area.corner.x : area.corner.z, corner_across = axis == 0 ? area.corner.z : area.corner.x;
    // Mth.inverseLerp(value, min, max) = (value - min) / (max - min)
    if (width > 0.0) {
        const double start = static_cast<double>(corner_along) + static_cast<double>(entity_width) / 2.0;
        out[0] = std::clamp((along - start - 0.0) / (width - 0.0), 0.0, 1.0);
    } else {
        out[0] = 0.5;
    }
    out[1] =
        height > 0.0 ? std::clamp((ents_.y[row] - static_cast<double>(area.corner.y) - 0.0) / (height - 0.0), 0.0, 1.0) : 0.0;
    out[2] = across - (static_cast<double>(corner_across) + 0.5);
}

// ---------------------------------------------------------------------------- portals: where they are

// The index of the nether portal's blocks - what vanilla keeps as points of interest (PoiTypes.NETHER_PORTAL:
// every state of the block) and PortalForcer.findClosestPortalPosition searches. A search for the other side
// reads this and not the chunks: of the 17 x 17 chunks about a place in the overworld it needs none in the world
// but the one its answer is in. Kept beside the chunks (`portals.bin`), written with the world's other files.
// Every change of a block goes through Game::set_block, which tells it; what the index says and the world does
// not (a file older than its chunks) is found when the block is looked at, and forgotten.
void Game::portal_block_changed(BlockPos pos, bool is_portal) {
    const u64 key = chunk_key(pos.x >> 4, pos.z >> 4);
    const u32 packed =
        static_cast<u32>(pos.x & 15) | static_cast<u32>(pos.z & 15) << 4 | static_cast<u32>(pos.y - world_.min_y()) << 8;
    if (is_portal) {
        std::vector<u32>& list = portal_blocks_[key];
        if (std::find(list.begin(), list.end(), packed) == list.end()) list.push_back(packed);
    } else {
        const auto at = portal_blocks_.find(key);
        if (at == portal_blocks_.end()) return;
        std::erase(at->second, packed);
        if (at->second.empty()) portal_blocks_.erase(at);
    }
    portals_unsaved_ = true;
}

// A chunk that enters the world: what it holds of the portal's blocks is what the index says of it from here on -
// of a chunk that was written and whose portals.bin was not (the server fell between the two), of one an import
// made. (A section that has no such state in its palette is not walked.)
void Game::index_portals(const world::Chunk& c) {
    const u64 key = chunk_key(c.x, c.z);
    std::vector<u32> found;
    for (u32 si = 0; si < c.sections_count; ++si) {
        const world::Section& s = c.sections[si];
        bool any = false;
        if (s.bits == 0) {
            any = is_nether_portal(s.single);
        } else if (s.bits == world::Section::kDirectBits) {
            any = true;
        } else {
            const u16* refs = s.refs();
            for (u32 i = 0; i < s.palette_len && !any; ++i) any = refs[i] && is_nether_portal(s.palette[i]);
        }
        if (!any) continue;
        for (u32 i = 0; i < world::Section::kVolume; ++i)  // (y z x, as a section counts)
            if (is_nether_portal(s.get(i))) found.push_back((i & 15) | (i >> 4 & 15) << 4 | (si * 16 + (i >> 8)) << 8);
    }
    const auto at = portal_blocks_.find(key);
    if (at == portal_blocks_.end() ? found.empty() : at->second == found) return;
    if (found.empty())
        portal_blocks_.erase(at);
    else
        portal_blocks_[key] = std::move(found);
    portals_unsaved_ = true;
}

namespace {
constexpr u8 kPortalsVersion = 1, kPlacedPortalsVersion = 2;
}

// portals.bin: u8 version, of version 2: i16 the y of the world's lowest block (lowest_unsaid, where it is 1), VarInt chunks,
// then for each: i32 x, i32 z, VarInt n, n times (u8 x | z << 4, u16 y above the world's lowest). Read as the world opens, on
// this thread (as the maps are).
void Game::load_portals() {
    const std::string dir = info_.chunk_dir(dimension_);
    if (dir.empty()) return;
    std::FILE* f = std::fopen((dir + "/portals.bin").c_str(), "rb");
    if (!f) return;
    std::vector<u8> bytes;
    u8 part[4096];
    for (usize n; (n = std::fread(part, 1, sizeof part, f)) > 0 && bytes.size() < (64u << 20);)
        bytes.insert(bytes.end(), part, part + n);
    std::fclose(f);
    Reader r(bytes.data(), bytes.size());
    const u8 version = r.u8v();
    if (version != kPortalsVersion && version != kPlacedPortalsVersion) {
        LOG_WARN("%s/portals.bin is not a file this server wrote: no portal is known until it is used", dir.c_str());
        return;
    }
    const u32 height = static_cast<u32>(world_.max_y() - world_.min_y() + 1);
    // (The dimension may begin elsewhere by now, or end: a data pack that came, or went.)
    const i32 lowest = version == kPlacedPortalsVersion         ? static_cast<i16>(r.be16())
                       : lowest_unsaid(dimension_) == INT32_MIN ? world_.min_y()
                                                                : lowest_unsaid(dimension_);
    const u32 up = static_cast<u32>(lowest - world_.min_y());
    for (u32 chunks = r.varint(); r.ok && chunks; --chunks) {
        const i32 cx = static_cast<i32>(r.be32()), cz = static_cast<i32>(r.be32());
        std::vector<u32> list;
        for (u32 n = r.varint(); r.ok && n; --n) {
            const u32 xz = r.u8v(), y = r.be16() + up;
            if (r.ok && y < height) list.push_back(xz | y << 8);
        }
        if (r.ok && !list.empty()) portal_blocks_[chunk_key(cx, cz)] = std::move(list);
    }
    if (!r.ok) LOG_WARN("%s/portals.bin ends too early: the portals behind that are known when they are used", dir.c_str());
}

void Game::save_portals() {
    if (!portals_unsaved_) return;
    const std::string dir = info_.chunk_dir(dimension_);
    if (dir.empty()) return;
    base::ByteBuf out;
    const bool said = world_.min_y() != lowest_unsaid(dimension_);
    u8* head = put_u8(out.reserve(3 + kVarIntMaxBytes), said ? kPlacedPortalsVersion : kPortalsVersion);
    if (said) head = put_be16(head, static_cast<u16>(world_.min_y()));
    out.commit(put_varint(head, static_cast<u32>(portal_blocks_.size())));
    for (const auto& [key, list] : portal_blocks_) {
        u8* p = out.reserve(8 + kVarIntMaxBytes + list.size() * 3);
        p = put_be32(put_be32(p, static_cast<u32>(chunk_x(key))), static_cast<u32>(chunk_z(key)));
        p = put_varint(p, static_cast<u32>(list.size()));
        for (const u32 packed : list) p = put_be16(put_u8(p, static_cast<u8>(packed)), static_cast<u16>(packed >> 8));
        out.commit(p);
    }
    files_.write(dir + "/portals.bin", {out.data, out.len});
    portals_unsaved_ = false;
}

// PortalForcer.findClosestPortalPosition(approximateExitPos, toNether, worldBorder): of the portal's blocks
// within 16 blocks either way - 128 where this is not the nether - the nearest, and of those the lowest
// ("min(comparingDouble(distSqr).thenComparingInt(getY))"; two that are as near and as low: vanilla takes the one
// its hash sets come to first, this the one of the lower chunk and the older entry). False: none. `waits`: the
// chunk the answer is in is not in the world yet, and is asked for.
bool Game::find_portal(BlockPos near, bool at_once, BlockPos& out, bool& waits) {
    const i32 radius = dimension_ == kNetherDimension ? 16 : 128;
    waits = false;
    for (;;) {
        const i32 chunk_radius = (radius >> 4) + 1;  // PoiManager.getInSquare: "Math.floorDiv(radius, 16) + 1"
        bool any = false;
        BlockPos best{};
        double best_distance = 0;
        for (i32 cx = (near.x >> 4) - chunk_radius; cx <= (near.x >> 4) + chunk_radius; ++cx) {
            for (i32 cz = (near.z >> 4) - chunk_radius; cz <= (near.z >> 4) + chunk_radius; ++cz) {
                const auto at = portal_blocks_.find(chunk_key(cx, cz));
                if (at == portal_blocks_.end()) continue;
                for (const u32 packed : at->second) {
                    const BlockPos pos{cx * 16 + static_cast<i32>(packed & 15), world_.min_y() + static_cast<i32>(packed >> 8),
                                       cz * 16 + static_cast<i32>(packed >> 4 & 15)};
                    if (std::abs(pos.x - near.x) > radius || std::abs(pos.z - near.z) > radius || !in_border(pos)) continue;
                    const double dx = pos.x - near.x, dy = pos.y - near.y, dz = pos.z - near.z;
                    const double distance = dx * dx + dy * dy + dz * dz;  // Vec3i.distSqr
                    if (!any || distance < best_distance || (distance == best_distance && pos.y < best.y)) {
                        any = true;
                        best = pos, best_distance = distance;
                    }
                }
            }
        }
        if (!any) return false;
        // "filter(pos -> level.getBlockState(pos).hasProperty(HORIZONTAL_AXIS))": the block is looked at.
        if (!chunks_here(best.x, best.z, best.x, best.z, at_once)) {
            waits = true;
            return false;
        }
        if (is_nether_portal(world_.block(best.x, best.y, best.z))) {
            out = best;
            return true;
        }
        portal_block_changed(best, false);  // (the index was older than the world: forgotten, and looked again)
    }
}

// ServerChunkCache.hasChunk, as near as this server can say it of a vanilla one: something holds the chunk in the world - a
// player, or a portal's ticket. A player's tickets are of the level that ticks entities (PLAYER_TICKET_LEVEL: 31), one for each
// chunk within the server's view distance, and a chunk is whole up to level 33: two further out than that (compared: a player
// so many chunks away, records_probe -k border_portal). This server need not have those two: the caller asks for them. (What it
// keeps a while longer with nobody near, a vanilla server has let go.)
bool Game::chunk_held(i32 cx, i32 cz) {
    const i32 far = static_cast<i32>(s_.view_distance) + 2;
    for (u32 pi = 0; pi < players_.size(); ++pi)
        if (pload_[pi] != 0 && std::abs(pcx_[pi] - cx) <= far && std::abs(pcz_[pi] - cz) <= far) return true;
    return world_.find(cx, cz) && ticketed(cx, cz, true);
}

// PortalForcer.createPortal(origin, portalAxis): a frame of obsidian, two by three inside, as near `origin` as
// there is ground and room for one - or, where there is none within sixteen blocks, in the air, on a platform of
// its own. The rectangle of its portal blocks; false: nowhere ("Unable to create a portal").
//
// `had`: the chunks that were held in the world when the search began (Arrival::had). Vanilla asks each column
// for its height first - "level.getHeight(Heightmap.Types.MOTION_BLOCKING, x, z)", which is the world's lowest y
// for a chunk that is not held (Level.getHeight: "if (hasChunk(...)) ... else getMinY()") - and only then for a
// block, which reads the chunk in. So of a chunk nobody was near, the first column the spiral comes to is passed
// by, and every later one is looked at: a portal made where nobody is stands a block beside where it would
// (compared with a vanilla server: command_probe's section dimension). Followed read for read.
bool Game::create_portal(BlockPos origin, u8 axis, u16 had, Rectangle& out) {
    const world::BlockState obsidian = static_cast<world::BlockState>(gen::block::kObsidian);
    // "Direction.get(AxisDirection.POSITIVE, portalAxis)" and its getClockWise: east and south, or south and west.
    const i32 dx = axis == 0 ? 1 : 0, dz = axis == 0 ? 0 : 1;
    const i32 cwx = axis == 0 ? 0 : -1, cwz = axis == 0 ? 1 : 0;
    const i32 min_y = world_.min_y();
    const i32 max_placeable = std::min(world_.max_y(), min_y + dim_type_.logical_height - 1);
    const i32 cx0 = (origin.x - 18) >> 4, cz0 = (origin.z - 18) >> 4;
    const auto bit = [&](i32 x, i32 z) { return static_cast<u16>(1u << (((z >> 4) - cz0) * 4 + ((x >> 4) - cx0))); };
    // level.getBlockState: the chunk is held from here on.
    const auto block = [&](i32 x, i32 y, i32 z) {
        had |= bit(x, z);
        return world_.block(x, y, z);
    };
    // canPortalReplaceBlock: "blockState.canBeReplaced() && blockState.getFluidState().isEmpty()"
    const auto replaceable = [&](i32 x, i32 y, i32 z) {
        const world::BlockState s = block(x, y, z);
        return world::is_replaceable(s) && world::fluid_of(s) == 0;
    };
    const auto can_host_frame = [&](BlockPos at, i32 offset) {
        for (i32 width = -1; width < 3; ++width) {
            for (i32 height = -1; height < 4; ++height) {
                const i32 x = at.x + dx * width + cwx * offset, y = at.y + height, z = at.z + dz * width + cwz * offset;
                if (height < 0 && !world::is_solid(block(x, y, z))) return false;
                if (height >= 0 && !replaceable(x, y, z)) return false;
            }
        }
        return true;
    };
    double closest_full = -1.0, closest_partial = -1.0;
    BlockPos full{}, partial{};
    // BlockPos.spiralAround(origin, 16, Direction.EAST, Direction.SOUTH), step for step.
    static constexpr i32 kStepX[4] = {1, 0, -1, 0}, kStepZ[4] = {0, 1, 0, -1};
    i32 leg = -1, leg_size = 0, leg_index = 0, x = origin.x, z = origin.z + 1;
    for (;;) {
        x += kStepX[(leg + 4) % 4], z += kStepZ[(leg + 4) % 4];
        if (leg_index >= leg_size) {
            if (leg >= 4 * 16) break;
            ++leg;
            leg_index = 0;
            leg_size = leg / 2 + 1;
        }
        ++leg_index;
        // "Math.min(maxPlaceableY, level.getHeight(Heightmap.Types.MOTION_BLOCKING, x, z))"; then the border is asked for the
        // column and the one beside it, the portal's way.
        if (UNLIKELY(!in_border({x, 0, z}) || !in_border({x + dx, 0, z + dz}))) continue;
        const world::Chunk* c = had & bit(x, z) ? world_.find(x >> 4, z >> 4) : nullptr;
        const u32 top = c ? c->motion_blocking_at(static_cast<u32>(x & 15) + static_cast<u32>(z & 15) * 16) : 0;
        const i32 height = std::min(max_placeable, min_y + static_cast<i32>(top));
        for (i32 y = height; y >= min_y; --y) {
            if (!replaceable(x, y, z)) continue;
            const i32 first_empty = y;
            while (y > min_y && replaceable(x, y - 1, z)) --y;
            if (y + 4 > max_placeable) continue;
            const i32 delta = first_empty - y;
            if (delta > 0 && delta < 3) continue;
            const BlockPos column{x, y, z};
            if (!can_host_frame(column, 0)) continue;
            const double ox = column.x - origin.x, oy = column.y - origin.y, oz = column.z - origin.z;
            const double distance = ox * ox + oy * oy + oz * oz;
            if (can_host_frame(column, -1) && can_host_frame(column, 1) && (closest_full == -1.0 || closest_full > distance)) {
                closest_full = distance;
                full = column;
            }
            if (closest_full == -1.0 && (closest_partial == -1.0 || closest_partial > distance)) {
                closest_partial = distance;
                partial = column;
            }
        }
    }
    if (closest_full == -1.0 && closest_partial != -1.0) {
        full = partial;
        closest_full = closest_partial;
    }
    if (closest_full == -1.0) {
        const i32 min_start = std::max(min_y + 1, 70), max_start = max_placeable - 9;
        if (max_start < min_start) return false;
        full = {origin.x - dx, std::clamp(origin.y, min_start, max_start), origin.z - dz};
        full.x = floor_int(world_.border().clamp_x(full.x)),
        full.z = floor_int(world_.border().clamp_z(full.z));  // clampToBounds
        for (i32 box = -1; box < 2; ++box)
            for (i32 width = 0; width < 2; ++width)
                for (i32 height = -1; height < 3; ++height)
                    set_block({full.x + width * dx + box * cwx, full.y + height, full.z + width * dz + box * cwz},
                              height < 0 ? obsidian : world::kAir);  // setBlockAndUpdate
    }
    for (i32 width = -1; width < 3; ++width)
        for (i32 height = -1; height < 4; ++height)
            if (width == -1 || width == 2 || height == -1 || height == 3)
                set_block({full.x + width * dx, full.y + height, full.z + width * dz}, obsidian);
    const world::BlockState portal = static_cast<world::BlockState>(
        world::block_info_of(static_cast<world::BlockState>(gen::block::kNetherPortal)).first_state + axis);
    for (i32 width = 0; width < 2; ++width)
        for (i32 height = 0; height < 3; ++height)
            set_block({full.x + width * dx, full.y + height, full.z + width * dz}, portal, kUpdateClients | kUpdateKnownShape);
    out.corner = full, out.width = 2, out.height = 3;
    return true;
}

// PortalShape.findCollisionFreePosition(bottomCenter, level, entity, dimensions): the place nearest `pos` at which
// what arrives is clear of the blocks - looked for within its own width about the place and a block up from it
// (CollisionGetter.findFreePosition: the box its centre may be in, less every collision box grown by half its
// size; of what is left, the point nearest the centre - VoxelShape.closestPointTo, the first of several as near
// in the order BitSetDiscreteVoxelShape.forAllBoxes gives boxes: y, x, then z, each run along z widened in x,
// then in y). The place itself where there is none, and for what is more than four blocks wide or tall.
//
// The grid is cut once, by every coordinate (vanilla joins shape by shape and cuts again by the boxes that were
// left: the same points, the same order but where two free places are as near to the thousandth of a pixel).
// Asked as nobody in particular: what arrives is not in this world yet (powder snow and scaffolding are what
// they are to a block being placed). A block that is not whole within the world border is in nobody's way
// ("filter(shape -> getWorldBorder() == null || getWorldBorder().isWithinBounds(shape.bounds()))").
void Game::collision_free_position(double pos[3], float width, float height) const {
    if (width > 4.0f || height > 4.0f) return;
    const double w = static_cast<double>(width), h = static_cast<double>(height);
    const double half = h / 2.0;
    const double centre[3] = {pos[0], pos[1] + half, pos[2]};
    // "AABB.ofSize(center, width, 0, width).expandTowards(0, 1, 0).inflate(1.0E-6)"
    const world::Aabb allowed = world::inflated(
        {{centre[0] - w / 2.0, centre[1], centre[2] - w / 2.0}, {centre[0] + w / 2.0, centre[1] + 1.0, centre[2] + w / 2.0}},
        1.0E-6, 1.0E-6, 1.0E-6);
    std::vector<world::Aabb> boxes;
    world::block_collision_boxes(world_, world::inflated(allowed, w, h, w), boxes, {}, true);
    std::vector<double> cuts[3];
    usize kept = 0;
    for (world::Aabb& b : boxes) {
        b = world::inflated(b, w / 2.0, h / 2.0, w / 2.0);
        if (!world::intersects(b, allowed)) continue;
        boxes[kept++] = b;
    }
    boxes.resize(kept);
    for (u32 a = 0; a < 3; ++a) {
        std::vector<double>& c = cuts[a];
        c.push_back(allowed.min[a]);
        c.push_back(allowed.max[a]);
        for (const world::Aabb& b : boxes)
            for (const double v : {b.min[a], b.max[a]})
                if (v > allowed.min[a] && v < allowed.max[a]) c.push_back(v);
        std::sort(c.begin(), c.end());
        usize n = 1;  // IndirectMerger: "if (!(lastValue >= value - 1.0E-7))" a coordinate is one of its own
        for (usize i = 1; i < c.size(); ++i)
            if (!(c[n - 1] >= c[i] - 1.0E-7)) c[n++] = c[i];
        c.resize(n);
        if (n < 2) return;
    }
    const u32 nx = static_cast<u32>(cuts[0].size() - 1), ny = static_cast<u32>(cuts[1].size() - 1),
              nz = static_cast<u32>(cuts[2].size() - 1);
    std::vector<u8> free(static_cast<usize>(nx) * ny * nz);
    const auto cell = [&](u32 x, u32 y, u32 z) -> u8& { return free[(static_cast<usize>(x) * ny + y) * nz + z]; };
    for (u32 x = 0; x < nx; ++x) {
        for (u32 y = 0; y < ny; ++y) {
            for (u32 z = 0; z < nz; ++z) {
                const double mid[3] = {(cuts[0][x] + cuts[0][x + 1]) / 2.0, (cuts[1][y] + cuts[1][y + 1]) / 2.0,
                                       (cuts[2][z] + cuts[2][z + 1]) / 2.0};
                bool taken = false;
                for (const world::Aabb& b : boxes)
                    taken |= mid[0] > b.min[0] && mid[0] < b.max[0] && mid[1] > b.min[1] && mid[1] < b.max[1] &&
                             mid[2] > b.min[2] && mid[2] < b.max[2];
                cell(x, y, z) = !taken;
            }
        }
    }
    const auto strip_full = [&](u32 z0, u32 z1, u32 x, u32 y) {
        if (x >= nx || y >= ny) return false;
        for (u32 z = z0; z < z1; ++z)
            if (!cell(x, y, z)) return false;
        return true;
    };
    const auto clear_strip = [&](u32 z0, u32 z1, u32 x, u32 y) {
        for (u32 z = z0; z < z1; ++z) cell(x, y, z) = 0;
    };
    bool found = false;
    double best[3] = {0, 0, 0}, best_d = 0;
    for (u32 y = 0; y < ny; ++y) {
        for (u32 x = 0; x < nx; ++x) {
            i32 start = -1;
            for (u32 z = 0; z <= nz; ++z) {
                if (z < nz && cell(x, y, z)) {
                    if (start == -1) start = static_cast<i32>(z);
                    continue;
                }
                if (start == -1) continue;
                const u32 z0 = static_cast<u32>(start);
                u32 end_x = x, end_y = y;
                clear_strip(z0, z, x, y);
                while (strip_full(z0, z, end_x + 1, y)) clear_strip(z0, z, ++end_x, y);
                for (;;) {
                    bool all = end_y + 1 < ny;
                    for (u32 cx = x; all && cx <= end_x; ++cx) all = strip_full(z0, z, cx, end_y + 1);
                    if (!all) break;
                    ++end_y;
                    for (u32 cx = x; cx <= end_x; ++cx) clear_strip(z0, z, cx, end_y);
                }
                // closestPointTo: "Mth.clamp(point, x1, x2)"; "if (currentClosest == null || distanceToSqr(x, y, z) <
                // distanceToSqr(currentClosest))"
                const double p[3] = {std::clamp(centre[0], cuts[0][x], cuts[0][end_x + 1]),
                                     std::clamp(centre[1], cuts[1][y], cuts[1][end_y + 1]),
                                     std::clamp(centre[2], cuts[2][z0], cuts[2][z])};
                const double dx = p[0] - centre[0], dy = p[1] - centre[1], dz = p[2] - centre[2];
                const double d = dx * dx + dy * dy + dz * dz;
                if (!found || d < best_d) {
                    found = true;
                    best_d = d;
                    best[0] = p[0], best[1] = p[1], best[2] = p[2];
                }
                start = -1;
            }
        }
    }
    if (!found) return;
    pos[0] = best[0], pos[1] = best[1] - half, pos[2] = best[2];  // "vec.subtract(0, halfHeight, 0)"
}

// EndPlatformFeature.createEndPlatform(level, origin, dropResources = true): five by five of obsidian under
// `origin`'s layer and three layers of air over it; what stands there and is neither is broken first, and drops.
void Game::create_end_platform(BlockPos origin) {
    const world::BlockState obsidian = static_cast<world::BlockState>(gen::block::kObsidian);
    for (i32 dz = -2; dz <= 2; ++dz) {
        for (i32 dx = -2; dx <= 2; ++dx) {
            for (i32 dy = -1; dy < 3; ++dy) {
                const BlockPos pos{origin.x + dx, origin.y + dy, origin.z + dz};
                const world::BlockState want = dy == -1 ? obsidian : world::kAir;
                if (world::block_of(world_.block(pos.x, pos.y, pos.z)) == world::block_of(want)) continue;
                break_block(pos, true);  // "newLevel.destroyBlock(blockPos, true, null)"
                set_block(pos, want);    // setBlockAndUpdate
            }
        }
    }
}

// PortalForcer.TICKET_RADIUS: "addTicketWithRadius(TicketType.PORTAL, ChunkPos.containing(pos), 3)" - the chunks
// about where something came through a portal stay in the world for a while with nobody near (TicketType.PORTAL:
// 300 ticks), so that what came is not left standing in a chunk that does not tick.
void Game::place_portal_ticket(i32 cx, i32 cz) { place_ticket(cx, cz, 3, 300); }

// ---------------------------------------------------------------------------- a portal that leads here

// A transition into this very dimension ("newLevel.dimension() == level.dimension()": the end's portal where the
// world's spawn is in the end, a gateway): it is no crossing - the entity stays what it is, and is moved when the
// place is known (Entity.teleportSameDimension; a player: "connection.teleport(...)" and no more). In vanilla that is at once,
// whatever has to be read or made for it: here it is a loop later, or as many as that takes, and until then it has no tick on
// this side (waits_for_exit; tick_entities) - a pearl would fly on, land here and bring its owner to the wrong place. (A
// player's own goes on - its client is there, and moves it - but for the portal's part of it.)
void Game::arrive_here(u32 row, const Arrival& a) {
    InPortal& st = watch_portal(row);
    if (st.waits) return;  // (on its way already)
    st.waits = true;
    wake(ents_.slot[row]);  // (one at rest is not asked in its turn)
    locals_.push_back({ents_.handle(row), a});
}

// What waits for its exit is moved by something else, or is another body from now on (a player that comes back from death): in
// vanilla it had been there long since, and that came behind it. The portal takes it nowhere any more.
void Game::forget_exit(u32 row) {
    InPortal* st = in_portal(row);
    if (LIKELY(!st || !st->waits)) return;
    st->waits = false;
    std::erase_if(locals_, [&](const Local& l) { return l.who == st->who; });
}

void Game::place_locals() {
    std::vector<Local> waiting;
    waiting.swap(locals_);
    for (Local& l : waiting) {
        const u32 row = ents_.resolve(l.who);
        if (row == kNone) continue;
        const bool player = row < players_.size();
        InPortal* const in = in_portal(row);
        if (UNLIKELY(!in || !in->waits)) continue;  // (forget_exit, by what was done for another of these)
        // (One that is in no level by now - it died, and that is over - or that goes to another: the same.)
        if (player && UNLIKELY((ents_.flags[row] & entity::flag::kGone) || (dirty_[row] & kLeaving))) {
            in->waits = false;
            continue;
        }
        if (l.arrival.kind == Arrival::kGatewayWithoutExit) {  // (server/end/gateways.cpp)
            BlockPos exit{};
            if (!find_gateway_exit({static_cast<i32>(l.arrival.x), static_cast<i32>(l.arrival.y), static_cast<i32>(l.arrival.z)},
                                   exit)) {
                locals_.push_back(l);
                continue;
            }
            l.arrival.kind = Arrival::kGateway;
            l.arrival.x = exit.x, l.arrival.y = exit.y, l.arrival.z = exit.z;
        }
        Arrival a = l.arrival;
        describe_arrival(row, a);  // (as it is now: it has not left)
        Coming who = coming(a, player, player ? &players_[row].respawn : nullptr);
        who.pearl = ents_.type[row] == entity_type::kEnderPearl;
        Placed at;
        const Found found = find_place(a, who, false, at);
        if (found == Found::kWaits) {
            l.arrival.kind = a.kind, l.arrival.search = a.search;  // (how far the look has got)
            locals_.push_back(l);
            continue;
        }
        if (InPortal* st = in_portal(row)) st->waits = false;  // it ticks again, wherever it is
        // (Its own place was here and is none any more, and the world's spawn is in another dimension: on to that.)
        if (UNLIKELY(found == Found::kGoesOn) && player) {
            a.kind = at.on_kind, a.from = static_cast<u8>(dimension_);
            mark_leaving(row, at.on, a);
            continue;
        }
        if (found != Found::kPlaced || at.as_saved) continue;  // (it stays where it is)
        if (player && at.missing_respawn) send(row, cb::GameEvent{cb::GameEvent::kNoRespawnBlockAvailable, 0});
        const double moves[3] = {at.vx, at.vy, at.vz};
        teleport(row, at.x, at.y, at.z, at.relatives, at.yaw, at.pitch, false, moves);
        const u32 now = ents_.resolve(l.who);
        if (UNLIKELY(now == kNone)) continue;
        if (UNLIKELY(is_vehicle(now))) {  // (the transition of who sits on it ends as its own does)
            std::vector<u32> all;
            ents_.riding.indirect(ents_.slot[now], all);
            for (const u32 slot : all) after_arrival(ents_.by_slot(slot), at);
        }
        after_arrival(now, at);
    }
    // A search nobody waits for any more is given up - who asked went elsewhere, or the gateway was told an exit by somebody
    // else: whoever goes in next begins anew, with the end as it is then.
    std::erase_if(gateway_searches_, [&](const GatewaySearch& s) {
        const BlockPos at = s.entry;
        const bool wanted = std::any_of(locals_.begin(), locals_.end(), [&](const Local& l) {
            return l.arrival.kind == Arrival::kGatewayWithoutExit && l.arrival.x == at.x && l.arrival.y == at.y &&
                   l.arrival.z == at.z;
        });
        if (!wanted) LOG_DEBUG("Nobody waits for where the gateway at %d, %d, %d leads: looked for no more", at.x, at.y, at.z);
        return !wanted;
    });
}

// EndGatewayBlock.getPortalDestination: where the gateway's block entity says (TheEndGatewayBlockEntity.
// getPortalPosition, of what server/blocks/portal_blocks.cpp keeps of it). One that keeps no exit leads nowhere - but in
// the end, where one is found for it: "if (this.exitPortal == null && currentLevel.dimension() == Level.END)"
// (server/end/gateways.cpp).
void Game::go_through_gateway(u32 row, const InPortal& st) {
    BlockPos exit{};
    Arrival a;
    a.kind = Arrival::kGateway;
    if (!gateway_exit_portal(st.entry, exit)) {
        if (dimension_ != kEndDimension || !gateway_at(st.entry)) return;
        a.kind = Arrival::kGatewayWithoutExit;
        exit = st.entry;
    }
    a.x = exit.x, a.y = exit.y, a.z = exit.z;
    a.axis = gateway_exact_teleport(st.entry) ? 1 : 0;
    a.from = static_cast<u8>(dimension_);
    arrive_here(row, a);
}

}  // namespace server
