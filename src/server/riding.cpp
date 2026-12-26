// SPDX-License-Identifier: GPL-3.0-or-later
// Who sits on whom (Entity.startRiding, stopRiding, positionRider, rideTick ... and what the classes make of them, 26.3): the one
// way on and off, where a rider sits, who steers, and the tick of who sits on something. The relation itself is
// entity/riding.hpp's, the places are gen_riding.py's and phys/riding.hpp's; what a boat, a cart, a pig, a horse does of its own
// is in a file of its own. docs/conventions/riding.md.
#include "phys/riding.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

#include "base/java_number.hpp"
#include "base/log.hpp"
#include "entity/bucketed.hpp"
#include "server/game.hpp"
#include "server/mobs/behaviors.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/cubes.hpp"
#include "server/mobs/pickup.hpp"
#include "server/mobs/piglins.hpp"
#include "server/records/criteria.hpp"
#include "server/records/tracks.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;
namespace gr = proto::gen::riding;
namespace ed = proto::gen::entity_data;
namespace equip = item::equip;
namespace flag = entity::flag;

namespace {

const gr::Row& rides_as(u32 type) { return gr::kRows[type]; }

// BlockTags.PORTALS
bool in_portals(world::BlockState s) {
    const auto is = [block = world::block_of(s)](u32 state) {
        return block == world::block_of(static_cast<world::BlockState>(state));
    };
    return is(gen::block::kNetherPortal) || is(gen::block::kEndPortal) || is(gen::block::kEndGateway);
}

}  // namespace

// ---------------------------------------------------------------------------- may it?

// Entity.canRide: "!isShiftKeyDown() && boardingCooldown <= 0" - and three that ride nothing.
bool Game::can_ride(u32 row, u32) const {
    if (rides_as(ents_.type[row]).flags & gr::kNeverRides) return false;
    if ((ents_.shared_flags[row] >> entity::shared_flag::kShiftKeyDown) & 1) return false;
    if (LIKELY(boarding_.empty())) return true;
    const entity::Handle who = ents_.handle(row);
    const i32 age = tick_count(row);
    return std::none_of(boarding_.begin(), boarding_.end(), [&](const Boarding& b) { return b.who == who && b.until > age; });
}

// canAddPassenger: "passengers.isEmpty()", or what its class has for it.
bool Game::can_add_passenger(u32 vehicle, u32) const {
    const gr::Row& v = rides_as(ents_.type[vehicle]);
    if (passenger_count(vehicle) >= v.room) return false;
    if (v.eyes == gr::kEyesWater) return !boat_eyes_in_water(vehicle);
    if (v.eyes == gr::kEyesLava) return !mount_eyes_in_lava(vehicle);  // Strider: "!isEyeInFluid(FluidTags.LAVA)"
    return true;
}

// ---------------------------------------------------------------------------- on and off

bool Game::start_riding(u32 row, u32 vehicle, bool force, bool event) {
    // Piglin.startRiding: "if (isBaby() && entityToRide.is(HOGLIN)) entityToRide = getTopPassenger(entityToRide, 3)"
    if (UNLIKELY(ents_.type[row] == entity_type::kPiglin && ents_.type[vehicle] == entity_type::kHoglin) &&
        Behaviors::is_baby(*this, row))
        for (u32 left = 3; left != 1 && is_vehicle(vehicle); --left) vehicle = first_passenger(vehicle);
    // Shulker.startRiding: "setAttachFace(Direction.DOWN)", whatever comes of it
    if (UNLIKELY(ents_.type[row] == entity_type::kShulker)) ents_.set_attach(row, world::kDown);
    if (vehicle == row || vehicle_of(row) == vehicle) return false;
    if (rides_as(ents_.type[vehicle]).flags & gr::kCarriesNobody) return false;
    if (ents_.riding.carries(ents_.slot[row], ents_.slot[vehicle]))
        return false;  // "while (vehicle.vehicle != null) if (vehicle.vehicle == this) return false"
    if (!force && !(can_ride(row, vehicle) && can_add_passenger(vehicle, row))) return false;
    if (is_passenger(row)) {
        const entity::Handle self = ents_.handle(row), on = ents_.handle(vehicle);
        stop_riding(row);
        if ((row = ents_.resolve(self)) == kNone || (vehicle = ents_.resolve(on)) == kNone) return false;
    }
    if (row < players_.size() &&
        UNLIKELY(!tracker_.sees(row, vehicle))) {  // (made in this very tick, or in a chunk still to come)
        prepare_tracker();
        tracker_.show_now(row, vehicle, out(row));
    }
    ents_.set_pose(row, gen::pose::kStanding);
    // addPassenger: "if (passenger instanceof Player && !(getFirstPassenger() instanceof Player)) list.add(0, passenger)"
    const bool player = row < players_.size();
    ents_.board(row, vehicle, player && first_passenger(vehicle) >= players_.size());
    tracker_.passengers_changed(vehicle);
    const u32 slot = ents_.slot[row], on = ents_.slot[vehicle];
    wake(slot), wake(on);  // (and neither comes to rest again while one is on the other: Game::sleep)
    if ((on >= movers_.size() || movers_[on].kind == gp::kMoverNone) &&
        std::find(still_mounts_.begin(), still_mounts_.end(), on) == still_mounts_.end())
        still_mounts_.push_back(on);
    if (entity::is_horse(ents_.type[vehicle])) horse_boarded(vehicle, row);
    if (const auto fn = hooks_of(ents_.type[vehicle]).boarded; UNLIKELY(fn != nullptr)) fn(*this, vehicle, row);
    if (event) {
        game_event(events::kEntityMount, ents_.x[vehicle], ents_.y[vehicle], ents_.z[vehicle], row);
        // "entityToRide.getIndirectPassengersStream().filter(e -> e instanceof ServerPlayer).forEach(player ->
        // CriteriaTriggers.START_RIDING_TRIGGER.trigger((ServerPlayer) player))": every player on it, whoever got on.
        std::vector<u32> riders;
        ents_.riding.indirect(on, riders);
        for (const u32 who : riders)
            if (const u32 pi = ents_.by_slot(who); pi < players_.size()) Criteria::started_riding(*this, pi);
        row = ents_.by_slot(slot), vehicle = ents_.by_slot(on);  // (what that rewards may have made entities)
    }
    if (!player) {
        // Mob.startRiding: "if (result && isLeashed()) dropLeash()". (A knot may be gone of it, and a lead lie there: rows have
        // moved.)
        if (UNLIKELY(leashed(row))) let_go(slot, true);
        return true;
    }
    // ServerPlayer.startRiding: it is put where it sits, its client is told so - which goes on looking where it looks -, of the
    // effects its mount is under, and of who sits there.
    position_rider(vehicle, row);
    teleport(row, ents_.x[row], ents_.y[row], ents_.z[row], kRelYRot | kRelXRot, ents_.yaw[row], ents_.pitch[row], false, nullptr,
             false, true);
    if (living(vehicle)) {
        tell_effects(row, vehicle);
        tell_own_attributes(row, vehicle);  // (which vanilla has told whoever sees it all along)
    }
    send_passengers(row, vehicle);
    return true;
}

void Game::stop_riding(u32 row) {
    const u32 vehicle = vehicle_of(row);
    if (vehicle == kNone) return;
    remove_vehicle(row);
    if (UNLIKELY(ents_.type[row] == entity_type::kShulker))  // Shulker.stopRiding: "yBodyRot = 0.0f"
        if (ai::Mind* mind = mind_of(ents_.slot[row])) mind->body_yaw = 0.0f;
    if (living(row)) dismount_vehicle(row, vehicle);
}

void Game::remove_vehicle(u32 row) {
    const u32 vehicle = vehicle_of(row);
    if (vehicle == kNone) return;
    const bool player = row < players_.size();
    ents_.get_off(row);
    tracker_.passengers_changed(vehicle);
    // removePassenger: "passenger.boardingCooldown = 60", which each of its ticks takes one of - and Player.removeVehicle has it
    // nought again.
    if (!player) {
        std::erase_if(boarding_, [&](const Boarding& b) {
            const u32 of = ents_.resolve(b.who);
            return of == kNone || of == row || b.until <= tick_count(of);
        });
        boarding_.push_back({ents_.handle(row), java_add(tick_count(row), 60)});
    }
    if (UNLIKELY(is_cushion(vehicle)) && ents_.slot[vehicle] != removed_)  // Cushion.removePassenger
        play_sound(gen::sound::kEntityCushionGetUp, cb::Sound::kSourceNeutral, ents_.x[vehicle], ents_.y[vehicle],
                   ents_.z[vehicle], 1.0f, 1.0f);
    if (const auto fn = hooks_of(ents_.type[vehicle]).got_off; UNLIKELY(fn != nullptr)) fn(*this, vehicle, row);
    // Entity.removeVehicle. (Who leaves with its chunk tells nobody: unride.)
    game_event(events::kEntityDismount, ents_.x[vehicle], ents_.y[vehicle], ents_.z[vehicle], row);
    if (player) {  // ServerPlayer.removeVehicle
        if (living(vehicle))
            for (const entity::Active& a : ents_.effects.list(ents_.slot[vehicle]))
                send(row, cb::RemoveMobEffect{ents_.net_id(vehicle), a.now.effect});
        send_passengers(row, vehicle);
    }
}

// Where it goes from there: nowhere, if it is itself what is gone; to where it sits, or beside that if something is in the way,
// if its vehicle is - or stands in a portal; else to where its vehicle puts who gets off.
void Game::dismount_vehicle(u32 row, u32 vehicle) {
    double to[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    if (ents_.slot[row] == removed_) {  // "teleportTarget = position()": a player's client is told of that as of any other
        if (row < players_.size()) dismount_to(row, to);
        return;
    }
    const auto block_of = [&] {
        return world_.block(floor_int(ents_.x[vehicle]), floor_int(ents_.y[vehicle]), floor_int(ents_.z[vehicle]));
    };
    if (ents_.slot[vehicle] == removed_ || in_portals(block_of())) {
        to[1] = std::max(to[1], ents_.y[vehicle]);
        if (const PoseSize size = size_of(row); size.width <= 4.0f && size.height <= 4.0f) {
            const double w = static_cast<double>(size.width), h = static_cast<double>(size.height), half = h / 2.0;
            const double centre[3] = {to[0] + 0.0, to[1] + half, to[2] + 0.0};
            const double reach[3] = {w / 2.0, h / 2.0, w / 2.0}, box[3] = {w, h, w};
            double free[3];
            if (find_free_position(centre, reach, box, who_asks(row), free))
                to[0] = free[0], to[1] = free[1] - half, to[2] = free[2];
        }
    } else {
        dismount_location(vehicle, row, to);
    }
    dismount_to(row, to);
}

void Game::eject_passengers(u32 row) {
    const entity::Handle self = ents_.handle(row);
    while (const u32 n = passenger_count(row)) {
        stop_riding(row_of_slot(ents_.riding.passengers(ents_.slot[row])[n - 1]));
        if ((row = ents_.resolve(self)) == kNone) return;
    }
}

void Game::unride(u32 row, bool leaves) {
    if (LIKELY(!ents_.mounted(row))) return;
    if (leaves) {
        if (const u32 vehicle = vehicle_of(row); vehicle != kNone) ents_.get_off(row), tracker_.passengers_changed(vehicle);
        while (is_vehicle(row)) ents_.get_off(first_passenger(row));
        return;
    }
    const entity::Handle self = ents_.handle(row);
    const u32 other = std::exchange(removed_, ents_.slot[row]);
    stop_riding(row);
    while ((row = ents_.resolve(self)) != kNone && is_vehicle(row)) stop_riding(first_passenger(row));
    removed_ = other;
}

// ---------------------------------------------------------------------------- who steers

// Mob.hasValidEquippableItemForSlot: "hasItemInSlot(slot) && isEquippableInSlot(getItemBySlot(slot), slot)" - something is there
// that belongs there, of what it may wear and where it may: a tag puts a saddle on a donkey that nobody has tamed, or on a llama,
// and neither is saddled by it.
bool Game::wears_rightly(u32 row, u32 slot) const {
    const entity::Cold* c = ents_.cold(row);
    if (!c) return false;
    const ItemStack& worn = c->worn[slot];
    return !worn.empty() && worn.equip_slot() == slot && can_use_slot(row, slot) && pickup::fits(worn, ents_.type[row]);
}

bool Game::saddled(u32 row) const { return wears_rightly(row, equip::kSaddle); }

void Game::turn_ridden(u32 row, float yaw, float pitch) {
    // Entity.setRot, and setXRot: "Math.clamp(xRot % 360.0f, -90.0f, 90.0f)"
    ents_.yaw[row] = std::fmod(yaw, 360.0f), ents_.pitch[row] = phys::clamp_pitch(std::fmod(pitch, 360.0f));
    if (ai::Mind* mind = mind_of(ents_.slot[row])) mind->body_yaw = ents_.yaw[row];
    set_head_yaw(row, ents_.yaw[row]);
}

u32 Game::controlling_passenger(u32 row) const {
    const u32 first = first_passenger(row);
    if (first == kNone) return kNone;
    const bool player = first < players_.size();
    switch (rides_as(ents_.type[row]).driver) {
        case gr::kDriverNobody: return kNone;
        case gr::kDriverBoat: return player ? first : kNone;
        case gr::kDriverSaddle:
            if (player && saddled(row)) return first;
            break;
        case gr::kDriverHarness:  // HappyGhast: "isWearingBodyArmor() && !isOnStillTimeout()", and a player
            if (player && !ents_.shown(row, ed::happy_ghast::kStaysStill) && wears_rightly(row, equip::kBody)) return first;
            break;
        case gr::kDriverStick:
            if (player && saddled(row)) {
                const u32 stick =
                    ents_.type[row] == entity_type::kPig ? gen::item::kCarrotOnAStick : gen::item::kWarpedFungusOnAStick;
                const Inventory& inv = players_[first].menu.inv;  // Player.isHolding: either hand
                if (inv.selected_item().item() == stick || inv.items[inv::kOffhand].item() == stick) return first;
            }
            break;
        default: break;
    }
    // Mob.getControllingPassenger: "if (!isNoAi() && getFirstPassenger() instanceof Mob rider && rider.canControlVehicle())"
    const entity::Cold* c = ents_.cold(row);
    if (player || (c && (c->bits & entity::cold::kNoAi)) || !entity_type::kInfo[ents_.type[first]].mob) return kNone;
    return rides_as(ents_.type[first]).flags & gr::kSteersNothing ? kNone : first;
}

// Entity.getControlledVehicle: what it sits on, where it steers that.
u32 Game::controlled_vehicle(u32 row) const {
    const u32 vehicle = vehicle_of(row);
    return vehicle != kNone && controlling_passenger(vehicle) == row ? vehicle : kNone;
}

// ---------------------------------------------------------------------------- where it sits

// Entity.getPassengerRidingPosition(passenger): the vehicle's place and the point of its class (getPassengerAttachmentPoint).
// (LivingEntity.getScale is one here, and the size of a young one is in its points.)
void Game::seat_of(u32 vehicle, u32 row, double at[3]) const {
    const u32 type = ents_.type[vehicle];
    const gr::Row& v = rides_as(type);
    const gr::Row& r = rides_as(ents_.type[row]);
    const bool young = vehicle >= players_.size() && Behaviors::is_baby(*this, vehicle);
    const float yaw = ents_.yaw[vehicle];
    const u32 on = passenger_count(vehicle);
    const i32 place = ents_.riding.place(ents_.slot[vehicle], ents_.slot[row]);
    double seat[3] = {0.0, 0.0, 0.0};
    switch (v.seat) {
        case gr::kSeatCamel: {
            phys::CamelBack back;
            back.index = place, back.on = on;
            back.animal = (r.flags & gr::kAnimal) != 0, back.baby = young;
            back.sits = ents_.last_pose_tick(vehicle) < 0;  // isCamelSitting
            back.pose_time = camel_pose_time(vehicle);
            back.in_transition = camel_in_transition(vehicle);
            back.height = size_of(vehicle).height;
            back.scale = young ? 0.6f : 1.0f;  // Camel.getAgeScale
            phys::camel_point(back, yaw, seat);
            break;
        }
        case gr::kSeatHorse: {  // AbstractHorse: up and back, as far as it rears
            phys::passenger_point(young ? v.young : v.grown, place, 1.0f, yaw, seat);
            const double rears = static_cast<double>(horse_stand_anim(vehicle)), scale = young ? 0.5 : 1.0;
            const double back[3] = {0.0, 0.15 * rears * scale, -0.7 * rears * scale};
            double more[3];
            phys::turned(back, yaw, more);
            for (u32 a = 0; a < 3; ++a) seat[a] = seat[a] + more[a];
            break;
        }
        case gr::kSeatCube:  // AbstractCubeMob: "(double) dimensions.height() - 0.015625 * (double) getSize() * (double) scale"
            // ("getScale() * getAgeScale()": of a sulfur cube that is young a half.)
            seat[1] = static_cast<double>(size_of(vehicle).height) -
                      0.015625 * static_cast<double>(CubeCode::size(*this, vehicle)) * (young ? 0.5 : 1.0);
            break;
        case gr::kSeatBoat: {  // AbstractBoat
            const bool chest = v.room == 1;
            float ahead = chest ? 0.15f : 0.0f;  // getSinglePassengerXOffset
            if (on > 1) {
                ahead = place == 0 ? 0.2f : -0.6f;
                if (r.flags & gr::kAnimal) ahead += 0.2f;
            }
            const float height = size_of(vehicle).height;
            const bool raft = type == entity_type::kBambooRaft || type == entity_type::kBambooChestRaft;
            const double point[3] = {0.0, static_cast<double>(raft ? height * 0.8888889f : height / 3.0f),
                                     static_cast<double>(ahead)};
            phys::turned(point, yaw, seat);
            break;
        }
        case gr::kSeatCart:
            if (r.flags & gr::kLowInCarts) break;  // LOWERED_PASSENGER_ATTACHMENT: its floor
            [[fallthrough]];
        default: {
            // Its points go with its size (EntityDimensions.scale: "attachments.scale(...)"): a salmon's and a pufferfish's, a
            // goat's that jumps far. What a lid lifts sits on that, and a sniffer that digs, and a warden that digs or comes up,
            // has a box of its own (DIGGING_DIMENSIONS; "EntityDimensions.fixed(..)"), which says of no point: its top.
            const float scale = UNLIKELY(sized_by_figure(type))  ? entity::body_scale(type, figure(vehicle))
                                : UNLIKELY(jumps_small(vehicle)) ? 0.7f
                                                                 : scale_by_class(vehicle);
            phys::passenger_point(young ? v.young : v.grown, place, scale, yaw, seat);
            const entity::Cold* c = type == entity_type::kSniffer ? ents_.cold(vehicle) : nullptr;
            const u8 pose = ents_.pose[vehicle];
            if (UNLIKELY(type == entity_type::kShulker || (c && c->state == entity::sniffer::kDigging) ||
                         (type == entity_type::kWarden && (pose == gen::pose::kDigging || pose == gen::pose::kEmerging))))
                seat[1] = static_cast<double>(size_of(vehicle).height);
        }
    }
    at[0] = ents_.x[vehicle] + seat[0], at[1] = ents_.y[vehicle] + seat[1], at[2] = ents_.z[vehicle] + seat[2];
}

// ...less "passenger.getVehicleAttachmentPoint(this)".
void Game::riding_position(u32 vehicle, u32 row, double at[3]) const {
    const gr::Row& r = rides_as(ents_.type[row]);
    double own[3];
    seat_of(vehicle, row, at);
    if (r.climbs != 0.0 && size_of(vehicle).width <= size_of(row).width)
        own[0] = 0.0, own[1] = r.climbs, own[2] = 0.0;  // Spider, CaveSpider.getVehicleAttachmentPoint
    else
        phys::vehicle_point(row >= players_.size() && Behaviors::is_baby(*this, row) ? r.young : r.grown, scale_by_class(row),
                            ents_.yaw[row], own);
    for (u32 a = 0; a < 3; ++a) at[a] = at[a] - own[a];
}

void Game::position_rider(u32 vehicle, u32 row) {
    double at[3];
    riding_position(vehicle, row, at);
    put_at(row, at[0], at[1], at[2]);
    if (UNLIKELY(rides_as(ents_.type[vehicle]).flags & gr::kTurnsBody) && living(row)) {  // "livingEntity.yBodyRot = yBodyRot"
        const ai::Mind* its = mind_of(ents_.slot[vehicle]);
        if (ai::Mind* mind = mind_of(ents_.slot[row]); mind && its) mind->body_yaw = its->body_yaw;
    }
    if (entity::is_boat(ents_.type[vehicle])) boat_turns_rider(vehicle, row);
}

void Game::put_at(u32 row, double x, double y, double z) {
    const double old_x = ents_.x[row], old_z = ents_.z[row];
    ents_.x[row] = x, ents_.y[row] = y, ents_.z[row] = z;
    const u32 slot = ents_.slot[row];
    if (row < players_.size()) {
        // (The body its connection ticks is there too, and what is under it is for its next travel to find.)
        phys::OwnWay& own = players_[row].own;
        own.at[0] = x, own.at[1] = y, own.at[2] = z;
        own.stands = false;
        movers_[slot].body.has_support = false;
        ents_.flags[row] |= flag::kMoved;  // (whom it sees is asked anew, whether its client says anything or not: ChunkMap.tick)
        const i32 cx = chunk_of(x), cz = chunk_of(z);
        if (UNLIKELY(cx != pcx_[row] || cz != pcz_[row])) view_behind(row);           // ChunkMap.tick: its view follows
        if (UNLIKELY(cx != chunk_of(old_x) || cz != chunk_of(old_z))) forget_near();  // (players_near)
        return move_in_push_grid(slot, x, z);
    }
    if (slot < item_of_slot_.size() && item_of_slot_[slot] != kNone) return move_item_cell(slot, old_x, old_z);
    if (slot < orbs_.size() && orbs_[slot].alive) return move_orb_cell(slot, old_x, old_z);
    if (slot >= movers_.size()) return;
    const Mover& mv = movers_[slot];
    if (mv.in_grid) move_in_push_grid(slot, x, z);
    if (mv.in_still_grid) move_in_still_grid(slot, x, z);
    if (UNLIKELY(mv.wall != kNone)) wake_at_wall(row);
}

void Game::position_passengers(u32 row) {
    if (LIKELY(!ents_.mounted(row))) return;
    std::vector<u32> all;
    ents_.riding.indirect(ents_.slot[row], all);  // (each before those on it)
    for (const u32 slot : all) position_rider(vehicle_of(ents_.by_slot(slot)), ents_.by_slot(slot));
}

// ---------------------------------------------------------------------------- where it gets off

// BlockGetter.getBlockFloorHeight: how high one stands in the block, on what is in it or on what comes up into it from below.
// Minus infinity: on nothing. `climbs`: of DismountHelper.nonClimbableShape - a ladder and an open trapdoor are no floor.
double Game::floor_height(BlockPos at, bool climbs) const {
    namespace st = world::state;
    constexpr double kNothing = -std::numeric_limits<double>::infinity();
    const auto top = [&](i32 y) {
        if (climbs && (st::kStand[world_.block(at.x, y, at.z)] & st::kStandNoFloor)) return kNothing;
        return world::collision_reach(world_, at.x, y, at.z).high;
    };
    if (const double in = top(at.y); in != kNothing) return in;
    const double below = top(at.y - 1);
    return below >= 1.0 ? below - 1.0 : kNothing;
}

// DismountHelper.canDismountTo: is it in no block there, as large as it is in that pose (LivingEntity.getLocalBoundsForPose)?
// Whoever stands there is nothing to it, nor is what else is a wall; but it has to be within the world border. `width`: another
// than its own.
bool Game::can_dismount_to(u32 row, const double at[3], u32 pose, float width) const {
    PoseSize size = row < players_.size() ? pose_size(pose) : size_of(row);
    if (width != 0.0f) size.width = width;
    const world::Aabb box = world::entity_box(at[0], at[1], at[2], size.width, size.height);
    return world::no_collision(world_, box, world::kAskSections, who_asks(row)) && box_in_border(box);
}

// CollisionContext.of(entity), of whoever it is, where it is.
world::Who Game::who_asks(u32 row) const {
    const u32 slot = ents_.slot[row];
    if (row < players_.size()) return phys::who_is(player_kind(row), motion_of(row), movers_[slot].body);
    if (slot < movers_.size() && movers_[slot].kind == gp::kMoverLiving)
        return phys::who_is(kind_of(slot, row), motion_of(row), movers_[slot].body);
    world::Who who;
    who.somebody = true, who.bottom = ents_.y[row];
    return who;
}

// getDismountLocationForPassenger, of the vehicle's class: beside it, where there is a floor and room - for a player that stands,
// or crouches, or lies: whatever fits first is what it is left in ("passenger.setPose(dismountPose)") - and where nothing of
// all that is, on top of it.
void Game::dismount_location(u32 vehicle, u32 row, double at[3]) {
    const PoseSize size = size_of(vehicle);
    const double x = ents_.x[vehicle], y = ents_.y[vehicle], z = ents_.z[vehicle], top = y + static_cast<double>(size.height);
    const bool player = row < players_.size();
    // LivingEntity.getDismountPoses, Player's
    constexpr u8 kPoses[3] = {gen::pose::kStanding, gen::pose::kCrouching, gen::pose::kSwimming};
    const std::span<const u8> poses(kPoses, player ? 3 : 1);
    const auto valid = [](double floor) { return !std::isinf(floor) && floor < 1.0; };  // DismountHelper.isBlockFloorValid
    const auto takes = [&](double to_x, double to_y, double to_z, u8 pose, float width = 0.0f) {
        const double to[3] = {to_x, to_y, to_z};
        if (!can_dismount_to(row, to, pose, width)) return false;
        ents_.set_pose(row, pose);
        std::copy_n(to, 3, at);
        return true;
    };
    const auto middle = [](i32 block) { return static_cast<double>(block) + 0.5; };  // Vec3.upFromBottomCenterOf
    const double wide = static_cast<double>(size.width), its = static_cast<double>(size_of(row).width);
    const BlockPos block{floor_int(x), floor_int(y), floor_int(z)};
    switch (rides_as(ents_.type[vehicle]).exit) {
        case gr::kExitAnimal: {
            i32 offsets[8][2];
            phys::dismount_offsets(horizontal_direction(ents_.yaw[vehicle]), offsets);  // getMotionDirection: getDirection
            for (const u8 pose : poses)
                for (const auto& o : offsets) {
                    const BlockPos to{block.x + o[0], block.y, block.z + o[1]};
                    const double floor = floor_height(to);
                    if (valid(floor) && takes(middle(to.x), static_cast<double>(to.y) + floor, middle(to.z), pose)) return;
                }
            break;
        }
        case gr::kExitHorse: {  // on the side of its rider's right hand - or left, if that is its main one - and then on the
                                // other
            const entity::Cold* const c = ents_.cold(row);
            const bool right =
                player ? ents_.main_hand[row] == entity::kMainHandRight : !(c && (c->bits & entity::cold::kLeftHanded));
            const double limit = top + 0.75;  // dismountJumpLimit
            for (const float side : {right ? 90.0f : -90.0f, right ? -90.0f : 90.0f}) {
                double way[3];
                phys::escape_vector(wide, its, ents_.yaw[vehicle] + side, way);
                const double to_x = x + way[0], to_z = z + way[2];
                for (const u8 pose : poses) {
                    BlockPos to{floor_int(to_x), floor_int(y), floor_int(to_z)};
                    do {
                        const double floor = floor_height(to), stands = static_cast<double>(to.y) + floor;
                        if (stands > limit) break;
                        if (valid(floor) && takes(to_x, stands, to_z, pose)) return;
                        ++to.y;
                    } while (static_cast<double>(to.y) < limit);
                }
            }
            at[0] = x, at[1] = y, at[2] = z;  // "return position()"
            return;
        }
        case gr::kExitStrider: {  // where its rider looks, and to either side of that; out of the lava
            BlockPos seen[5 * 4];
            u32 n = 0;
            for (const float turn : {0.0f, -22.5f, 22.5f, -45.0f, 45.0f}) {
                double way[3];
                phys::escape_vector(wide, its, ents_.yaw[row] + turn, way);
                BlockPos to{floor_int(x + way[0]), floor_int(top), floor_int(z + way[2])};
                for (double from = top; from > y - 0.5 && n < std::size(seen); from = from - 1.0, --to.y)
                    if (std::none_of(seen, seen + n, [&](BlockPos s) { return s.x == to.x && s.y == to.y && s.z == to.z; }))
                        seen[n++] = to;
            }
            for (u32 i = 0; i < n; ++i) {
                const BlockPos to = seen[i];
                if (const world::FluidState f = world::fluid_of(world_.block(to.x, to.y, to.z));
                    f && world::fluid_family(f) == world::fluid::kLavaFamily)
                    continue;
                const double floor = floor_height(to);
                if (!valid(floor)) continue;
                for (const u8 pose : poses)
                    if (takes(middle(to.x), static_cast<double>(to.y) + floor, middle(to.z), pose)) return;
            }
            break;
        }
        case gr::kExitBoat: {  // where its rider looks, unless that is water: at the height of its rim, or a block below
            double way[3];
            phys::escape_vector(static_cast<double>(size.width * 1.4142135f), its, ents_.yaw[row], way);
            const double to_x = x + way[0], to_z = z + way[2];
            const BlockPos to{floor_int(to_x), floor_int(top), floor_int(to_z)}, below{to.x, to.y - 1, to.z};
            if (const world::FluidState f = world::fluid_of(world_.block(below.x, below.y, below.z));
                f && world::fluid_family(f) == world::fluid::kWaterFamily)
                break;
            const double floors[2] = {floor_height(to), floor_height(below)};
            for (const u8 pose : poses)
                for (u32 i = 0; i < 2; ++i)
                    if (valid(floors[i]) && takes(to_x, static_cast<double>(to.y - static_cast<i32>(i)) + floors[i], to_z, pose))
                        return;
            break;
        }
        case gr::kExitCart: {
            i32 offsets[8][2];
            phys::dismount_offsets(cart_direction(vehicle), offsets);
            for (const u8 pose : poses) {
                const float room = std::min((player ? pose_size(pose) : size_of(row)).width, 1.0f);  // dismountAreaReach, twice
                // POSE_DISMOUNT_HEIGHTS: who lies does not get down a block
                static constexpr i32 kHeights[3] = {0, 1, -1};
                for (const i32 up : std::span<const i32>(kHeights, pose == kPoses[2] ? 2 : 3))
                    for (const auto& o : offsets) {
                        const BlockPos to{block.x + o[0], block.y + up, block.z + o[1]};
                        const double floor = floor_height(to, true);
                        if (valid(floor) && takes(middle(to.x), static_cast<double>(to.y) + floor, middle(to.z), pose, room))
                            return;
                    }
            }
            // On top of it, then, as tall as what is over it lets it be (DismountHelper.findCeilingFrom).
            const i32 from = floor_int(top);
            for (const u8 pose : poses) {
                const double height = static_cast<double>((player ? pose_size(pose) : size_of(row)).height);
                double ceiling = std::numeric_limits<double>::infinity();
                const i32 most = static_cast<i32>(std::ceil(top - static_cast<double>(from) + height));
                for (i32 up = 0; up < most; ++up)
                    if (const world::Reach r = world::collision_reach(world_, block.x, from + up, block.z); r.low <= r.high) {
                        ceiling = static_cast<double>(from + up) + r.low;
                        break;
                    }
                if (top + height > ceiling) continue;
                ents_.set_pose(row, pose);
                break;
            }
            break;
        }
        default: break;  // Entity's, HappyGhast's
    }
    at[0] = x, at[1] = top, at[2] = z;
}

// Entity.teleportTo(x, y, z): there at once, turned as it was, and who sits on it with it. ServerPlayer's is its connection's:
// its client is told, and goes on turned and moving as it was.
void Game::dismount_to(u32 row, const double at[3]) {
    if (row < players_.size()) {
        teleport(row, at[0], at[1], at[2], kRelDeltaX | kRelDeltaY | kRelDeltaZ | kRelRotateDelta | kRelYRot | kRelXRot,
                 ents_.yaw[row], ents_.pitch[row], false, nullptr, false, true);
        return;
    }
    snap_mob(row, at[0], at[1], at[2]);
    position_passengers(row);
}

// ---------------------------------------------------------------------------- the tick of who sits on something

// ServerLevel.tickPassenger, of everybody on it and on those: each behind what it sits on, depth first, by the lists as they are
// when the tick of what they sit on is over.
void Game::tick_passengers(u32 slot) {
    const auto push_those_on = [&](u32 on) {
        const std::span<const u32> all = ents_.riding.passengers(on);
        if (all.empty()) return;
        const entity::Handle vehicle = ents_.handle(ents_.by_slot(on));
        for (usize i = all.size(); i-- > 0;) ride_stack_.emplace_back(vehicle, ents_.handle(ents_.by_slot(all[i])));
    };
    const usize base = ride_stack_.size();
    push_those_on(slot);
    while (ride_stack_.size() > base) {
        const auto [on, who] = ride_stack_.back();
        ride_stack_.pop_back();
        u32 row = ents_.resolve(who);
        if (row == kNone) continue;
        // "if (entity.isRemoved() || entity.getVehicle() != vehicle) entity.stopRiding()": of another, too, that it got on since
        const u32 vehicle = ents_.resolve(on);
        if (vehicle == kNone || vehicle_of(row) != vehicle) {
            stop_riding(row);
            continue;
        }
        if (row >= players_.size() && UNLIKELY(!ticks_where_it_is(row))) {  // "entityTickList.contains(entity)"
            rider_waits(ents_.slot[row]);
            riders_wait(ents_.slot[row]);
            continue;
        }
        ride_tick(vehicle, row);
        if ((row = ents_.resolve(who)) != kNone) push_those_on(ents_.slot[row]);
    }
}

// Entity.rideTick: it has no velocity of its own, has its tick - all of it: it thinks, burns, falls and is pushed out of the way
// as if it stood there -, and is where it sits again.
void Game::ride_tick(u32 vehicle, u32 row) {
    const u32 slot = ents_.slot[row];
    if (row < players_.size()) {
        // Player.rideTick: "if (wantsToStopRiding() && isPassenger()) { stopRiding(); return; }". (The tick itself is its
        // connection's: tick_players.)
        if (players_[row].shift) return stop_riding(row);
        ents_.vx[row] = ents_.vy[row] = ents_.vz[row] = 0.0;
        const double was[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
        position_rider(vehicle, row);
        Tracks::reset_fall_distance(*this, row);
        rode_so_far(row, vehicle, ents_.x[row] - was[0], ents_.y[row] - was[1], ents_.z[row] - was[2]);
        return;
    }
    if (const u8 kind = slot < movers_.size() ? movers_[slot].kind : u8{gp::kMoverNone}; kind != gp::kMoverNone) {
        const entity::Handle self = ents_.handle(row);
        ents_.vx[row] = ents_.vy[row] = ents_.vz[row] = 0.0;
        tick_out_of_turn(slot, row, kind);
        if ((row = ents_.resolve(self)) == kNone) return;
        if (living(row)) {
            movers_[slot].body.fall_distance = 0;  // LivingEntity.rideTick: "resetFallDistance()"
            leave_underwater(row);
            if ((row = ents_.resolve(self)) == kNone) return;
        }
        vehicle = vehicle_of(row);
    }
    if (vehicle == kNone) return;  // "if (isPassenger()) getVehicle().positionRider(this)"
    position_rider(vehicle, row);
    // AbstractSkeleton, Drowned.rideTick: "if (getControlledVehicle() instanceof PathfinderMob mob) yBodyRot = mob.yBodyRot"
    if (UNLIKELY(rides_as(ents_.type[row]).flags & gr::kBodyOfMount) && controlled_vehicle(row) == vehicle) {
        const ai::Mind* its = mind_of(ents_.slot[vehicle]);
        if (ai::Mind* mind = mind_of(slot); mind && its) mind->body_yaw = its->body_yaw;
    }
}

// "if (isEyeInFluid(FluidTags.WATER) && !(its eyes are in a bubble column)) { ...; if (isPassenger() && getVehicle() != null &&
// getVehicle().dismountsUnderwater()) stopRiding(); }", of what lives. (Vanilla's is in the middle of the tick; here it is behind
// it: the rest of that tick it still has where it sat.)
void Game::leave_underwater(u32 row) {
    const u32 vehicle = vehicle_of(row);
    if (vehicle == kNone || !(rides_as(ents_.type[vehicle]).flags & gr::kDismountsUnderwater)) return;
    if (!movers_[ents_.slot[row]].body.eyes_in_water || !alive(row)) return;
    const double eyes = ents_.y[row] + static_cast<double>(size_of(row).eyes);
    const u32 block = world::block_of(world_.block(floor_int(ents_.x[row]), floor_int(eyes), floor_int(ents_.z[row])));
    if (block == world::block_of(static_cast<world::BlockState>(gen::block::kBubbleColumn))) return;
    stop_riding(row);
}

// A tick that is not had at its own place among the others: who rides has it behind its vehicle, and in a game that stands there
// is no pass at all. Its ticks are counted by the pass (Mover::born: tick_count), as of one that has a tick in each when its
// place comes; a rider's place is passed by, and takes one off (tick_entities) - which this puts on again: ahead of the tick,
// where the place is behind it already, and else behind it - so that the tick finds the count that it is, either way.
void Game::tick_out_of_turn(u32 slot, u32 row, u8 kind) {
    const entity::Handle self = ents_.handle(row);
    const bool passed = entities_ticked_ && movers_[slot].order < ticked_;
    if (passed) --movers_[slot].born;
    const u32 other = std::exchange(in_turn_, slot);
    tick_by_kind(slot, row, kind);
    in_turn_ = other;
    if (ents_.resolve(self) == kNone) return;
    if (!passed) --movers_[slot].born;
    if (UNLIKELY(movers_[slot].body.happened | movers_[slot].body.stepped)) tell_ticked(slot);  // (as Game::tick_entities)
    if (UNLIKELY(movers_[slot].body.told)) entities_told(slot);
}

// One whose turn does not come: its vehicle has none, or its own chunk does not tick. It is no older for it, and what it counts
// waits (passed_by, freeze_item) - but its place in the pass has taken that tick off it already.
void Game::rider_waits(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    if (row < players_.size() || slot >= movers_.size() || movers_[slot].kind == gp::kMoverNone) return;
    if (movers_[slot].kind == gp::kMoverItem)
        freeze_item(slot);
    else
        passed_by(slot, row);
    --movers_[slot].born;
}

void Game::riders_wait(u32 slot) {
    if (LIKELY(ents_.riding.passengers(slot).empty())) return;
    std::vector<u32> all;
    ents_.riding.indirect(slot, all);
    for (const u32 who : all) rider_waits(who);
}

void Game::tick_still_mounts() {
    for (usize i = 0; i < still_mounts_.size();) {
        const u32 slot = still_mounts_[i], row = ents_.by_slot(slot);
        if (row == kNone || !is_vehicle(row) || (slot < movers_.size() && movers_[slot].kind != gp::kMoverNone)) {
            still_mounts_[i] = still_mounts_.back();
            still_mounts_.pop_back();
            continue;
        }
        ++i;
        if (is_passenger(row)) continue;  // (its own vehicle's tick brings theirs)
        if (LIKELY(ticks_where_it_is(row)))
            tick_passengers(slot);
        else
            riders_wait(slot);
    }
}

// "!runsNormally() && !(entity instanceof Player) && entity.countPlayerPassengers() <= 0": in a game that stands, what a player
// sits on ticks - and with it whoever else sits there, whom nobody asks.
bool Game::ticks_frozen(u32 row) {
    if (LIKELY(!ents_.mounted(row))) return false;
    aboard_.clear();
    ents_.riding.indirect(ents_.riding.root(ents_.slot[row]), aboard_);
    return std::any_of(aboard_.begin(), aboard_.end(), [&](u32 who) { return ents_.by_slot(who) < players_.size(); });
}

void Game::tick_steered_frozen() {
    if (LIKELY(ents_.riding.none())) return;
    ride_roots_.clear();
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (!is_passenger(pi)) continue;
        const u32 root = ents_.riding.root(ents_.slot[pi]);
        if (std::find(ride_roots_.begin(), ride_roots_.end(), root) == ride_roots_.end()) ride_roots_.push_back(root);
    }
    const auto place = [&](u32 slot) { return slot < movers_.size() ? movers_[slot].order : kNone; };
    std::sort(ride_roots_.begin(), ride_roots_.end(), [&](u32 a, u32 b) { return place(a) < place(b); });
    for (usize i = 0; i < ride_roots_.size(); ++i) {
        const u32 slot = ride_roots_[i], row = ents_.by_slot(slot);
        if (row == kNone || !ticks_where_it_is(row)) continue;
        if (slot < movers_.size() && movers_[slot].kind != gp::kMoverNone) tick_out_of_turn(slot, row, movers_[slot].kind);
        if (ents_.by_slot(slot) != kNone) tick_passengers(slot);
    }
}

void Game::fall_to_passengers(u32 row, double distance, float modifier, u32 type) {
    if (LIKELY(!is_vehicle(row))) return;
    std::vector<entity::Handle> all;
    for (const u32 slot : ents_.riding.passengers(ents_.slot[row])) all.push_back(ents_.handle(ents_.by_slot(slot)));
    for (const entity::Handle who : all)
        if (const u32 of = ents_.resolve(who); of != kNone) cause_fall_damage(of, distance, modifier, type);
}

// ---------------------------------------------------------------------------- pushed

// Entity.isPushable: a boat and a cart always; a horse while nobody sits on it; else what lives, and stands where something ticks
// - but who holds on to a wall, a spectator and an armor stand (LivingEntity.isPushable), a creaking that may not move, and
// whoever's class says otherwise (ClassHooks::pushable: a warden in the ground).
bool Game::pushable(u32 row) const {
    if (entity::is_hull(ents_.type[row])) return true;
    if (!living(row)) return false;
    if (const auto fn = hooks_of(ents_.type[row]).pushable; UNLIKELY(fn != nullptr))
        if (const Answer says = fn(*this, row); says != Answer::kSuper) return says == Answer::kYes;
    if (UNLIKELY(creaking_frozen(row))) return false;
    if (gp::kEntity[ents_.type[row]].pushed_anyhow) return !is_vehicle(row);
    if (gp::kFlight[ents_.type[row]].never_pushed) return false;  // Bat.isPushable
    const u32 slot = ents_.slot[row];
    if (slot >= movers_.size() || movers_[slot].body.climbs || dead_or_dying(row)) return false;
    if (row < players_.size()) return !players_[row].spectator();
    return movers_[slot].kind == gp::kMoverLiving && ticks_where_it_is(row);
}

// "NO_SPECTATORS.and(Entity::isPushable)"
void Game::pushables_in(const world::Aabb& box, u32 but, std::vector<u32>& out) const {
    const double reach = static_cast<double>(push_half_width_);
    push_grid_.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                        push_cell_of(box.max[2] + reach), [&](u32 slot) {
                            const u32 row = ents_.by_slot(slot);
                            if (slot == but || (row < players_.size() && players_[row].spectator())) return;
                            if (pushable(row) && world::intersects(box, box_of(row)) && !out_of_sections(row, box))
                                out.push_back(slot);
                        });
}

// EntitySelector.pushableBy: ...of whom the two teams' rules let it push - one whose own says never, nobody.
void Game::pushables_by(u32 slot, const world::Aabb& box, std::vector<u32>& out) const {
    const usize first = out.size();
    pushables_in(box, slot, out);
    if (LIKELY(!teams_hold_ || out.size() == first)) return;
    const u32 row = ents_.by_slot(slot);
    out.erase(std::remove_if(out.begin() + static_cast<std::ptrdiff_t>(first), out.end(),
                             [&](u32 other) { return !pushes_by_team(row, ents_.by_slot(other)); }),
              out.end());
}

// ArmorStand.pushEntities, whose box a cart is in that somebody could ride: "if (distanceToSqr(entity) <= 0.2) entity.push(this)"
// - from the cart's side, behind its tick, for a stand that nothing moves has none here.
void Game::stands_push(u32 slot) {
    u32 row = ents_.by_slot(slot);
    if (row == kNone || ents_.type[row] != entity_type::kMinecart) return;
    const world::Aabb box = box_of(row);
    const double reach = static_cast<double>(push_half_width_);
    u32 stands[4], n = 0;  // (as close as that there is hardly room for two)
    push_grid_.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                        push_cell_of(box.max[2] + reach), [&](u32 other) {
                            const u32 at = ents_.by_slot(other);
                            if (LIKELY(ents_.type[at] != entity_type::kArmorStand) || n == std::size(stands)) return;
                            const double dx = ents_.x[at] - ents_.x[row], dy = ents_.y[at] - ents_.y[row],
                                         dz = ents_.z[at] - ents_.z[row];
                            if (dx * dx + dy * dy + dz * dz > 0.2 || movers_[other].body.no_physics) return;
                            if (world::intersects(box, box_of(at))) stands[n++] = other;
                        });
    for (u32 i = 0; i < n; ++i)
        if ((row = ents_.by_slot(slot)) != kNone) push_by(row, ents_.by_slot(stands[i]));
}

// Entity.push(Entity), of who is asked to be pushed: a boat's and a cart's are their own.
void Game::push_by(u32 who, u32 by) {
    if (same_vehicle(who, by)) return;
    if (entity::is_boat(ents_.type[who])) return boat_pushed(who, by);
    if (entity::is_cart(ents_.type[who])) return cart_pushed(who, by);
    push_apart(who, by);
}

// ...of no class's own: both are thrown apart, but whoever carries somebody.
void Game::push_apart(u32 who, u32 by) {
    const auto no_physics = [&](u32 row) {  // "if (!entity.noPhysics && !this.noPhysics)"
        const u32 slot = ents_.slot[row];
        return slot < movers_.size() && (movers_[slot].body.no_physics || movers_[slot].kind == gp::kMoverDragon);
    };
    if (UNLIKELY(no_physics(who) || no_physics(by))) return;
    const double a[3] = {ents_.x[who], ents_.y[who], ents_.z[who]}, b[3] = {ents_.x[by], ents_.y[by], ents_.z[by]};
    double xa, za;
    if (!phys::push_impulse(a, b, xa, za)) return;
    if (!is_vehicle(who) && pushable(who)) push(who, -xa, 0.0, -za);
    if (!is_vehicle(by) && pushable(by)) push(by, xa, 0.0, za);
}

// ---------------------------------------------------------------------------- what a client says of it

// "player.setLastClientInput(packet.input()); if (player.hasClientLoaded()) { player.resetLastActionTime();
// player.setShiftKeyDown(packet.input().shift()); }"
void Game::on_player_input(u32 pi, u8 flags) {
    Player& p = players_[pi];
    p.input = flags;
    if (!client_loaded(p)) return;
    acted(pi);
    p.shift = (flags & sb::PlayerInput::kShift) != 0;
    ents_.set_shared_flag(pi, entity::shared_flag::kShiftKeyDown, p.shift);
}

// Where the client that steers it says it is (ServerGamePacketListenerImpl.handleMoveVehicle). The server goes the same way for
// itself, from where it was last found good, and takes the client's word where the two do not differ by much and it is in nothing
// there that it was not in before; else the client is told where it is.
void Game::on_move_vehicle(u32 pi, const sb::MoveVehicle& m) {
    if (UNLIKELY(std::isnan(m.x) || std::isnan(m.y) || std::isnan(m.z) || !std::isfinite(m.yaw) || !std::isfinite(m.pitch)))
        return kick(pi, "multiplayer.disconnect.invalid_vehicle_movement");
    Player& p = players_[pi];
    if (awaits_answer(pi) || !client_loaded(p)) return;
    const u32 slot = ents_.riding.root(ents_.slot[pi]);
    const u32 row = ents_.by_slot(slot);
    if (row == pi || slot >= movers_.size() || movers_[slot].kind == gp::kMoverNone) return;  // (a body nothing moves here)
    const u32 type = ents_.type[row];
    const auto tell = [&] {
        send(pi, cb::MoveVehicle{ents_.x[row], ents_.y[row], ents_.z[row], ents_.yaw[row], ents_.pitch[row]});
    };
    if (controlling_passenger(row) != pi) {
        // "if (tickCount - vehiclePositionLastResetAt > 20 || vehicle.distanceToSqr(movingToPos) > Mth.square(1.0))": once a
        // second, or as often as it is off by more than a block. (The line is one a second either way: a client could have its
        // server write as much as it sends.)
        const double dx = ents_.x[row] - m.x, dy = ents_.y[row] - m.y, dz = ents_.z[row] - m.z;
        if (p.ticks - p.vehicle_told <= 20 && dx * dx + dy * dy + dz * dz <= 1.0) return;
        p.vehicle_told = p.ticks;
        if (std::string more; may_say(p.wrong_said, more))
            LOG_WARN("%s was expected to be controlling vehicle %s but was not. Resetting vehicle position.%s", p.name.c_str(),
                     std::string(entity_type::kNames[type]).c_str(), more.c_str());
        return tell();
    }
    if (p.steers != ents_.handle(row)) return;  // "vehicle == lastVehicle": it steers this since its last tick at the least
    const double to[3] = {std::clamp(m.x, -kMaxHorizontal, kMaxHorizontal), std::clamp(m.y, -kMaxVertical, kMaxVertical),
                          std::clamp(m.z, -kMaxHorizontal, kMaxHorizontal)};
    const float yaw = wrap_degrees(m.yaw), pitch = std::clamp(wrap_degrees(m.pitch), -90.0f, 90.0f);
    {
        const double dx = to[0] - p.vehicle_first[0], dy = to[1] - p.vehicle_first[1], dz = to[2] - p.vehicle_first[2];
        // (Its velocity is nought, as a rule: a blast in this very tick may have given it one, and what a tag says is any number.
        // Nobody is believed to have come further by it than a tick is ever looked at.)
        const double expected =
            std::min(ents_.vx[row] * ents_.vx[row] + ents_.vy[row] * ents_.vy[row] + ents_.vz[row] * ents_.vz[row],
                     3.0 * phys::kFastest * phys::kFastest);
        if (!(dx * dx + dy * dy + dz * dz - expected <= 100.0)) {
            if (std::string more; may_say(p.quick_said, more))
                LOG_WARN("%s (vehicle of %s) moved too quickly! %s,%s,%s%s", std::string(entity_type::kNames[type]).c_str(),
                         p.name.c_str(), base::java_double(dx).c_str(), base::java_double(dy).c_str(),
                         base::java_double(dz).c_str(), more.c_str());
            return tell();
        }
    }
    phys::Body& body = movers_[slot].body;
    const phys::Motion was = motion_of(row);
    phys::Motion now = was;
    // "if (vehicle instanceof LivingEntity living && living.onClimbable()) living.resetFallDistance()"
    if (living(row) && climbable({floor_int(was.pos[0]), floor_int(was.pos[1]), floor_int(was.pos[2])})) body.fall_distance = 0;
    phys::Kind kind = entity::is_boat(type) ? phys::kBoat : kind_of(slot, row);
    kind.steered = true;
    if (living(row)) kind.max_up_step = std::max(kind.max_up_step, 1.0f);  // LivingEntity.maxUpStep, with a player in front
    // What it went is kept for the blocks on it, which its tick asks (applyEffectsFromBlocks). A second packet in a tick goes on
    // from where the first began: one way, and not a list of them.
    const phys::Movement way = body.last[0];
    const u8 ways = body.moves;
    // vehicleRestsOnSomething, "vehicle.verticalCollisionBelow": by the last way it went up or down.
    const bool rests = body.vertical_collision_below;
    const double up = to[1] - p.vehicle_good[1];
    phys::Checked check;
    {
        phys::World w = phys_world(slot);
        phys::steered_goes(w, kind, now, body, p.vehicle_good.data(), to, check);
    }
    if (UNLIKELY(check.wrong))
        if (std::string more; may_say(p.wrong_said, more)) {
            const double dx = to[0] - now.pos[0], dz = to[2] - now.pos[2];
            LOG_WARN("%s (vehicle of %s) moved wrongly! %s%s", std::string(entity_type::kNames[type]).c_str(), p.name.c_str(),
                     base::java_double(std::sqrt(dx * dx + 0.0 + dz * dz)).c_str(), more.c_str());
        }
    ents_.yaw[row] = std::fmod(yaw, 360.0f), ents_.pitch[row] = pitch;  // absSnapTo, either way
    if (UNLIKELY(check.put_back)) {
        body.last[0] = way, body.moves = ways;           // removeLatestMovementRecording
        if (UNLIKELY(body.heard)) play_step(row, body);  // (Entity.move ended with it before anybody asked where it is)
        return tell();
    }
    if (ways != 0 && body.moves != 0)
        for (u32 a = 0; a < 3; ++a) body.last[0].from[a] = way.from[a];
    put_at(row, to[0], to[1], to[2]);
    ents_.flags[pi] |= flag::kMoved;  // ChunkMap.move(player)
    if (UNLIKELY(body.heard)) play_step(row, body);
    // handlePlayerKnownMovement
    const double went[3] = {to[0] - was.pos[0], to[1] - was.pos[1], to[2] - was.pos[2]};
    std::copy_n(went, 3, p.known);
    p.moved_this_tick = true;
    if (went[0] * went[0] + went[1] * went[1] + went[2] * went[2] > 9.999999747378752E-6) acted(pi);
    p.vehicle_good = {to[0], to[1], to[2]};
    // setOnGroundWithMovement(packet.onGround(), ...), doCheckFallDamage
    const bool on_ground = m.on_ground;
    {
        phys::World w = phys_world(slot);
        for (u32 a = 0; a < 3; ++a) now.pos[a] = to[a], now.vel[a] = was.vel[a];
        phys::steered_moved(w, kind, now, body, went, on_ground);
    }
    ents_.flags[row] = static_cast<u16>((ents_.flags[row] & ~flag::kOnGround) | (on_ground ? flag::kOnGround : 0));
    // clientVehicleIsFloating: it does not fall, rested on nothing before that, is none that flies (Entity.isFlyingVehicle: a
    // happy ghast that is grown) nor without a weight, and nothing is about it.
    p.aloft.vehicle_floats = false;
    if (LIKELY(up >= -0.03125) && !rests && !s_.allow_flight && !body.no_gravity &&
        !(type == entity_type::kHappyGhast && !Behaviors::is_baby(*this, row))) {
        const phys::World w = phys_world(slot);
        p.aloft.vehicle_floats = phys::nothing_around(w, kind, to);
    }
    if (entity::is_boat(type)) return boat_moved(row, went[1], on_ground);
    if (UNLIKELY(body.landed)) {  // Block.fallOn
        body.landed = false;
        body.fall_distance = body.landed_distance;
        const entity::Handle self = ents_.handle(row);
        const world::BlockState on = body.landed_on;
        const BlockPos at{body.landed_at[0], body.landed_at[1], body.landed_at[2]};
        const double fell = body.landed_distance;
        // LivingEntity.checkFallDamage: "onChangedBlock(level, pos)" (`body` is not good behind it)
        if (UNLIKELY(movers_[slot].boots)) {
            run_boots(row);
            if (ents_.resolve(self) == kNone) return;
        }
        fall_on(ents_.resolve(self), on, at, fell, false);
        if (ents_.resolve(self) != kNone)
            movers_[slot].body.fall_distance = 0;  // (a hit may drop things: the Movers may have moved)
    }
}

// ---------------------------------------------------------------------------- whose movement it is

// Who is asked how it moves where `row` is (Entity.getKnownMovement, getKnownSpeed). A player who does not steer what it sits on
// moves as that does ("vehicle != null && vehicle.getControllingPassenger() != this"); what a player steers moves as that player,
// whose client says where both of them are ("if (getControllingPassenger() instanceof Player && isAlive())").
u32 Game::moves_as(u32 row) const {
    const u32 np = static_cast<u32>(players_.size());
    if (LIKELY(!ents_.mounted(row))) return row;
    if (row < np) {
        const u32 vehicle = vehicle_of(row);
        if (vehicle == kNone || controlling_passenger(vehicle) == row) return row;
        row = vehicle;
    }
    const u32 steers = alive(row) ? controlling_passenger(row) : kNone;
    return steers < np ? steers : row;
}

// Entity.getKnownMovement: a player's is what its client said last, anybody else's its velocity.
std::array<double, 3> Game::known_movement(u32 row) const {
    const u32 by = moves_as(row);
    if (by < players_.size()) return {players_[by].known[0], players_[by].known[1], players_[by].known[2]};
    const std::array<double, 3> v{ents_.vx[by], ents_.vy[by], ents_.vz[by]};
    if (LIKELY(!entity::is_cart(ents_.type[by]))) return v;
    // OldMinecartBehavior.getKnownMovement: no faster than a cart goes
    if (std::isnan(v[0]) || std::isnan(v[1]) || std::isnan(v[2])) return {};
    return {std::clamp(v[0], -0.4, 0.4), v[1], std::clamp(v[2], -0.4, 0.4)};
}

// KineticWeapon.getMotion, before its "scale(20.0)": Entity.getKnownSpeed - of what is no player and rides, that of what is under
// them all. Of what no player moves that is how far it came in the tick before its last (Entity.computeSpeed, the head of its
// baseTick: note_known_speed; a cart keeps its own) - nothing, where it rests. Whoever nobody noted yet - in the first tick in
// which a spear is held out - has its velocity, which on the ground is not falling; so has primed TNT, which no speed hurts.
std::array<double, 3> Game::known_speed(u32 row) const {
    if (row >= players_.size() && is_passenger(row)) row = ents_.by_slot(ents_.riding.root(ents_.slot[row]));
    const u32 by = moves_as(row);
    if (by < players_.size()) return {players_[by].known[0], players_[by].known[1], players_[by].known[2]};
    if (UNLIKELY(entity::is_cart(ents_.type[by]))) {
        const u32 slot = ents_.slot[by];
        if (movers_[slot].asleep) return {};  // (nothing has moved it since, and no tick has said so)
        const Cart& cart = *carts_.find(slot);
        return {cart.went[0], cart.went[1], cart.went[2]};
    }
    if (const u32 slot = ents_.slot[by]; speeds_until_ != 0 && slot < known_speeds_.size()) {
        const KnownSpeed& k = known_speeds_[slot];
        if (k.who == ents_.handle(by) && k.pass >= speeds_from_) {
            // (Not in this pass nor in the one before it: it had no tick of its own then, for it rests - or stands where nothing
            // ticks.)
            if (movers_[slot].asleep || k.pass + 1 < entity_tick_) return {};
            return {k.speed[0], k.speed[1], k.speed[2]};
        }
    }
    return {ents_.vx[by], (ents_.flags[by] & flag::kOnGround) ? 0.0 : ents_.vy[by], ents_.vz[by]};
}

// Whoever holds a spear out asks how fast everybody is, for as long as it does (and two passes more) - and who pushes a sulfur
// cube, sitting on what they do not steer.
void Game::ask_known_speeds() {
    if (speeds_until_ == 0 || speeds_until_ < entity_tick_) speeds_from_ = std::max<u64>(entity_tick_, 1);
    speeds_until_ = entity_tick_ + 2;
}

// Entity.computeSpeed, as its tick begins: "lastKnownSpeed = position().subtract(lastKnownPosition);
// lastKnownPosition = position()". Of one that was not noted before - nobody asked then - it is what it moves by.
void Game::note_known_speed(u32 slot, u32 row) {
    if (slot >= known_speeds_.size()) known_speeds_.resize(std::max<usize>(ents_.slot_count(), slot + 1), KnownSpeed{});
    KnownSpeed& k = known_speeds_[slot];
    const entity::Handle who = ents_.handle(row);
    const double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    if (k.who == who && k.pass >= speeds_from_) {
        for (u32 a = 0; a < 3; ++a) k.speed[a] = at[a] - k.at[a];
    } else {
        k.speed[0] = ents_.vx[row], k.speed[1] = (ents_.flags[row] & flag::kOnGround) ? 0.0 : ents_.vy[row];
        k.speed[2] = ents_.vz[row];
    }
    for (u32 a = 0; a < 3; ++a) k.at[a] = at[a];
    k.who = who;
    k.pass = entity_tick_;
}

// Entity.waterSwimSound, doWaterSplashEffect: "Entity entity = requireNonNullElse(getControllingPassenger(), this)" - what
// somebody steers is as loud in the water as that one's velocity makes it (`scale`: as the two have it of such a one), and who
// sits has next to none. `own`: how loud it is by itself.
float Game::loud_as_steered(u32 row, float own, float scale) const {
    const u32 steers = UNLIKELY(ents_.mounted(row)) ? controlling_passenger(row) : kNone;
    if (LIKELY(steers == kNone)) return own;
    const double x = ents_.vx[steers], y = ents_.vy[steers], z = ents_.vz[steers];
    return std::min(1.0f,
                    static_cast<float>(std::sqrt(x * x * 0.20000000298023224 + y * y + z * z * 0.20000000298023224)) * scale);
}

// ServerGamePacketListenerImpl.tickPlayer ends with it: what it steers from now on, and where that is as the tick ends - from
// where its client may take it until the next.
void Game::note_steered(u32 pi) {
    Player& p = players_[pi];
    p.steers = 0;
    if (!is_passenger(pi)) return;
    const u32 row = ents_.by_slot(ents_.riding.root(ents_.slot[pi]));
    if (controlling_passenger(row) != pi) return;
    p.steers = ents_.handle(row);
    p.vehicle_first = p.vehicle_good = {ents_.x[row], ents_.y[row], ents_.z[row]};
}

// Entity.getGravity, of what a player may steer.
double Game::gravity_of(u32 row) const {
    const u32 slot = ents_.slot[row];
    if (movers_[slot].body.no_gravity) return 0.0;
    return living(row) ? ents_.attrs.value(slot, entity::attr::kGravity) : phys::kBoat.gravity;
}

// START_RIDING_JUMP: "if (player.getControlledVehicle() instanceof PlayerRideableJumping vehicle) { int data = packet.getData();
// if (vehicle.canJump() && data > 0) vehicle.handleStartJump(data) }"; STOP_RIDING_JUMP; OPEN_INVENTORY: "if (player.getVehicle()
// instanceof HasCustomInventoryScreen vehicle) vehicle.openCustomInventoryScreen(player)".
void Game::on_riding_command(u32 pi, const sb::PlayerCommand& c) {
    if (c.action == sb::PlayerCommand::kOpenInventory) {
        const u32 vehicle = vehicle_of(pi);
        if (vehicle == kNone) return;
        if (entity::is_boat(ents_.type[vehicle])) {
            if (open_hold(pi, vehicle)) {
                game_event_of(events::kContainerOpen, vehicle, pi);
                piglins::anger_nearby(*this, pi, true);
            }
        } else if (const auto fn = hooks_of(ents_.type[vehicle]).open_screen) {
            fn(*this, vehicle, pi);
        } else {
            open_horse_inventory(pi, vehicle);
        }
        return;
    }
    const u32 vehicle = controlled_vehicle(pi);
    if (vehicle == kNone) return;
    const i32 power = static_cast<i32>(c.data);
    if (const ClassHooks& own_code = hooks_of(ents_.type[vehicle]); own_code.jump) {
        if (c.action != sb::PlayerCommand::kStopRidingJump && power > 0 && own_code.can_jump(*this, vehicle))
            own_code.jump(*this, vehicle, power);
        return;
    }
    if (!entity::is_horse(ents_.type[vehicle])) return;
    const bool camel = entity::is_camel(ents_.type[vehicle]);
    if (c.action == sb::PlayerCommand::kStopRidingJump) return camel ? mount_jump_ends(vehicle) : horse_jump_ends(vehicle);
    if (power <= 0 || !(camel ? mount_jumps(vehicle) : horse_jumps(vehicle))) return;
    camel ? mount_jump(vehicle, power) : horse_jump(vehicle, power);
}

void Game::send_passengers(u32 pi, u32 vehicle) { tracker_.write_passengers(vehicle, *out_[pi]); }

}  // namespace server
