// SPDX-License-Identifier: GPL-3.0-or-later
// What is no player goes from one dimension to another, and what a portal does to who is in it -
// docs/conventions/dimensions.md, step 6: "Entities cross".
//
//   Entity.teleportCrossDimension                              ->  cross_entity(), mail_crossers() where it leaves;
//                                                                  take_crossers(), place_crossers() where it arrives
//   TeleportCommand.performTeleport, of what is no player      ->  teleport_entity_across()
//   what a TeleportTransition needs of the level it leads to   ->  find_place()
//   Entity.setAsInsidePortal, handlePortal, PortalProcessor    ->  set_inside_portal(), ...
//
// An entity crosses as the record a chunk keeps of it (server/persist.cpp: write_entity, read_entity): vanilla
// makes a new entity in the other level and loads it from the old one's saved tag ("newEntity.restoreFrom(this)"),
// so what survives a save survives a crossing, and what a tick works out again is worked out again. It is out of
// this world where that is decided - whoever saw it is told that it is gone - and in the other one a loop later:
// the first entry of that file's list of differences. The records go through the hub's hands (MailKind::kCross),
// which reads none of it: a server that stops knows so of everything that is between two games.
//
// The blocks themselves - what a portal is made of, how one is lit and how it breaks - are
// server/portal_blocks.cpp; their entityInside ends here.
#include <cmath>

#include "base/log.hpp"
#include "server/game.hpp"
#include "server/persist.hpp"

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;

// ---------------------------------------------------------------------------- leaving

// Entity.teleportCrossDimension, the side of the level it leaves: "newEntity.restoreFrom(this);
// this.removeAfterChangingDimensions()". False - and nothing done: it is a player (server/travel.cpp), or there is
// no such game, or that game does not tick ("A game does not send a traveller to a game that stands").
bool Game::cross_entity(u32 row, u32 dimension, const Arrival& arrival) {
    if (row < players_.size() || dimension == dimension_ || dimension >= kDimensionCount || game_stands(dimension)) return false;
    const u32 to = owner_of(dimension), slot = ents_.slot[row];
    if (!crossing_[to]) {
        crossing_[to] = std::make_unique<Crossers>();
        crossing_[to]->version = record::kEntitiesVersion;
        crossing_[to]->to = to;
    }
    Crossers::One& one = crossing_[to]->list.emplace_back();
    one.arrival = arrival;
    one.arrival.from = static_cast<u8>(dimension_);
    cross_scratch_.clear();
    write_entity(slot, cross_scratch_);
    one.record.assign(cross_scratch_.data, cross_scratch_.data + cross_scratch_.len);
    remove_entity(slot);
    return true;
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
    for (u32 to = 1; to < kOwners; ++to)
        if (crossing_[to]) box_.send(kHub, MailKind::kCross, {}, std::move(crossing_[to]));
}

// ---------------------------------------------------------------------------- arriving

void Game::take_crossers(std::unique_ptr<Crossers> came) {
    for (Crossers::One& one : came->list) came_across_.push_back({std::move(one), came->version});
}

// The head of a record (server/persist.cpp): what it is of, where it stood and how it moved.
bool Game::peek_entity(std::span<const u8> record, Coming& out) {
    Reader r(record.data(), record.size());
    r.u8v();
    out.type = r.varint();
    r.uuid();
    out.x = r.f64(), out.y = r.f64(), out.z = r.f64();
    out.vx = r.f64(), out.vy = r.f64(), out.vz = r.f64();
    out.yaw = r.f32(), out.pitch = r.f32();
    if (!r.ok || out.type >= entity_type::kCount) return false;
    // (Entity.getDimensions(getPose()): its type's. What is smaller than its type - a baby - is taken for grown
    // here: the place found for it has room to spare.)
    out.width = entity_type::kInfo[out.type].width;
    out.height = entity_type::kInfo[out.type].height;
    return true;
}

// The chunks that hold the blocks from (x0, z0) to (x1, z1) are in the world. Those that are not are asked
// for - or, `at_once`, read here and now (a server that stops has no later loop).
bool Game::chunks_here(i32 x0, i32 z0, i32 x1, i32 z1, bool at_once) {
    bool ready = true;
    for (i32 cz = z0 >> 4; cz <= z1 >> 4; ++cz) {
        for (i32 cx = x0 >> 4; cx <= x1 >> 4; ++cx) {
            if (world_.find(cx, cz)) continue;
            if (at_once) {
                world_.load(cx, cz);
            } else {
                world_.request(cx, cz);
                ready = false;
            }
        }
    }
    if (at_once) pump_chunks(0);  // (what the chunks hold of the game's is read: they are written whole again)
    return ready;
}

// Where an arrival will stand, and how. What needs a look at the world waits until the chunks it looks at are
// here (kWaits: asked again with the next loop); what cannot be placed at all goes back (kBounces).
Game::Found Game::find_place(const Arrival& a, const Coming& who, bool at_once, Placed& out) {
    switch (a.kind) {
        case Arrival::kExact: {
            // (An entity whose chunk is not in the world would be nobody's to keep: it waits for it.)
            const i32 bx = floor_int(a.x), bz = floor_int(a.z);
            if (!who.player && !chunks_here(bx, bz, bx, bz, at_once)) return Found::kWaits;
            out = {a.x, a.y, a.z, a.vx, a.vy, a.vz, a.yaw, a.pitch, a.on_ground, !who.player};
            return Found::kPlaced;
        }
        case Arrival::kBounce: {
            const i32 bx = floor_int(who.x), bz = floor_int(who.z);
            if (!who.player && !chunks_here(bx, bz, bx, bz, at_once)) return Found::kWaits;
            out = {who.x, who.y, who.z, who.vx, who.vy, who.vz, who.yaw, who.pitch, false, true};
            return Found::kPlaced;
        }
        default: return Found::kBounces;
    }
}

// Those that came are made entities of this world, each where its arrival says - when that is known.
// `at_once`: the server stops, and what waits is placed now.
void Game::place_crossers(bool at_once) {
    std::vector<CameAcross> came;
    came.swap(came_across_);
    for (CameAcross& c : came) {
        Coming who;
        if (!peek_entity(c.one.record, who)) {
            LOG_ERROR("an entity came from another dimension with a record that cannot be read: dropped");
            continue;
        }
        Placed at;
        Found found = find_place(c.one.arrival, who, at_once, at);
        if (found == Found::kWaits) {
            came_across_.push_back(std::move(c));
            continue;
        }
        if (found == Found::kBounces) {
            // Back the way it came, as it left - or, where that game ticks no more, it stays here, at the place it
            // left there: it is not lost.
            const u32 from = c.one.arrival.from, to = owner_of(from);
            if (c.one.arrival.kind != Arrival::kBounce && from != dimension_ && from < kDimensionCount && !game_stands(from) &&
                !at_once) {
                if (!crossing_[to]) {
                    crossing_[to] = std::make_unique<Crossers>();
                    crossing_[to]->version = c.version;
                    crossing_[to]->to = to;
                }
                if (crossing_[to]->version == c.version) {
                    c.one.arrival.kind = Arrival::kBounce;
                    c.one.arrival.from = static_cast<u8>(dimension_);
                    crossing_[to]->list.push_back(std::move(c.one));
                    continue;
                }
            }
            at = {who.x, who.y, who.z, who.vx, who.vy, who.vz, who.yaw, who.pitch, false, true};
        }
        Reader r(c.one.record.data(), c.one.record.size());
        u32 slot = kNone;
        if (!read_entity(r, c.version, &at, slot)) LOG_ERROR("an entity came from another dimension and the world is full: lost");
    }
}

// ---------------------------------------------------------------------------- portals

// Entity.setAsInsidePortal(portal, pos): the entity in `row` had its box in a block of a portal of `kind` at
// `pos` this tick. (What the entity itself must be to use one - Entity.canUsePortal - is asked here, not by
// the block.)
void Game::set_inside_portal(u32 row, PortalKind kind, proto::BlockPos pos) {
    (void)row, (void)kind, (void)pos;  // (step 6: being built)
}

}  // namespace server
