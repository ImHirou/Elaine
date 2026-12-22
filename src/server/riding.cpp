// SPDX-License-Identifier: GPL-3.0-or-later
// Who sits on whom (Entity.startRiding, stopRiding, positionRider, rideTick ... and what the classes make of them, 26.3): the one
// way on and off, where a rider sits, who steers, and the tick of who sits on something. The relation itself is
// entity/riding.hpp's, the places are gen_riding.py's and phys/riding.hpp's; what a boat, a cart, a pig, a horse does of its own
// is in a file of its own. docs/conventions/riding.md.
#include "phys/riding.hpp"

#include <algorithm>
#include <cmath>

#include "server/game.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace gr = proto::gen::riding;
namespace equip = item::equip;

namespace {
const gr::Row& rides_as(u32 type) { return gr::kRows[type]; }
}  // namespace

// ---------------------------------------------------------------------------- may it?

// Entity.canRide: "!isShiftKeyDown() && boardingCooldown <= 0" - and three that ride nothing.
bool Game::can_ride(u32 row, u32) const {
    if (rides_as(ents_.type[row]).flags & gr::kNeverRides) return false;
    if ((ents_.shared_flags[row] >> entity::shared_flag::kShiftKeyDown) & 1) return false;
    const entity::Handle who = ents_.handle(row);
    return std::none_of(boarding_.begin(), boarding_.end(),
                        [&](const Boarding& b) { return b.who == who && b.until > entity_tick_; });
}

// canAddPassenger: "passengers.isEmpty()", or what its class has for it.
bool Game::can_add_passenger(u32 vehicle, u32) const {
    const gr::Row& v = rides_as(ents_.type[vehicle]);
    if (passenger_count(vehicle) >= v.room) return false;
    if (v.eyes == gr::kEyesWater) return !boat_eyes_in_water(vehicle);
    return true;
}

// ---------------------------------------------------------------------------- on and off

bool Game::start_riding(u32 row, u32 vehicle, bool force, bool) {
    if (vehicle == row || vehicle_of(row) == vehicle) return false;
    if (rides_as(ents_.type[vehicle]).flags & gr::kCarriesNobody) return false;
    const u32 slot = ents_.slot[row], on = ents_.slot[vehicle];
    if (ents_.riding.carries(slot, on))
        return false;  // "while (vehicle.vehicle != null) if (vehicle.vehicle == this) return false"
    if (!force && !(can_ride(row, vehicle) && can_add_passenger(vehicle, row))) return false;
    if (is_passenger(row)) stop_riding(row);
    ents_.set_pose(row, proto::gen::pose::kStanding);
    // addPassenger: "if (passenger instanceof Player && !(getFirstPassenger() instanceof Player)) list.add(0, passenger)"
    const u32 first = first_passenger(vehicle);
    ents_.board(row, vehicle, row < players_.size() && first >= players_.size());
    tracker_.passengers_changed(vehicle);
    wake(slot), wake(on);
    if (entity::is_horse(ents_.type[vehicle])) horse_boarded(vehicle, row);
    if (row < players_.size()) {
        position_rider(vehicle, row);
        send_passengers(row, vehicle);
    }
    return true;
}

void Game::stop_riding(u32 row) {
    const u32 vehicle = vehicle_of(row);
    if (vehicle == kNone) return;
    ents_.get_off(row);
    tracker_.passengers_changed(vehicle);
    // removePassenger: "passenger.boardingCooldown = 60" - of a player, which its removeVehicle takes back, nought
    if (row >= players_.size()) boarding_.push_back({ents_.handle(row), entity_tick_ + 60});
    double at[3];
    dismount_location(vehicle, row, at);
    if (living(row)) dismount_to(row, at);
    if (row < players_.size()) send_passengers(row, vehicle);
}

void Game::eject_passengers(u32 row) {
    while (const u32 n = passenger_count(row)) stop_riding(row_of_slot(ents_.riding.passengers(ents_.slot[row])[n - 1]));
}

void Game::unride(u32 row, bool) {
    if (LIKELY(!ents_.mounted(row))) return;
    stop_riding(row);
    while (is_vehicle(row)) stop_riding(first_passenger(row));
}

// ---------------------------------------------------------------------------- who steers

bool Game::saddled(u32 row) const {
    const entity::Cold* c = ents_.cold(row);
    if (!c) return false;
    const ItemStack& saddle = c->worn[equip::kSaddle];
    return !saddle.empty() && saddle.equip_slot() == equip::kSaddle;
}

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

void Game::riding_position(u32 vehicle, u32 row, double at[3]) const {
    const auto young = [&](u32 of) {
        const entity::Cold* c = ents_.cold(of);
        return of >= players_.size() && c && is_small(of, *c);
    };
    const gr::Row& v = rides_as(ents_.type[vehicle]);
    const gr::Row& r = rides_as(ents_.type[row]);
    const i32 place = ents_.riding.place(ents_.slot[vehicle], ents_.slot[row]);
    double seat[3], own[3];
    phys::passenger_point(young(vehicle) ? v.young : v.grown, place, 1.0f, ents_.yaw[vehicle], seat);
    phys::vehicle_point(young(row) ? r.young : r.grown, 1.0f, ents_.yaw[row], own);
    at[0] = ents_.x[vehicle] + seat[0] - own[0];
    at[1] = ents_.y[vehicle] + seat[1] - own[1];
    at[2] = ents_.z[vehicle] + seat[2] - own[2];
}

void Game::position_rider(u32 vehicle, u32 row) {
    double at[3];
    riding_position(vehicle, row, at);
    snap_mob(row, at[0], at[1], at[2]);
    if (entity::is_boat(ents_.type[vehicle])) boat_turns_rider(vehicle, row);
}

void Game::position_passengers(u32 row) {
    if (LIKELY(!ents_.mounted(row))) return;
    std::vector<u32> all;
    ents_.riding.indirect(ents_.slot[row], all);  // (each before those on it)
    for (const u32 slot : all) position_rider(vehicle_of(ents_.by_slot(slot)), ents_.by_slot(slot));
}

// ---------------------------------------------------------------------------- where it gets off

void Game::dismount_location(u32 vehicle, u32, double at[3]) {
    at[0] = ents_.x[vehicle], at[1] = ents_.y[vehicle] + static_cast<double>(size_of(vehicle).height), at[2] = ents_.z[vehicle];
}

double Game::floor_height(BlockPos, bool) const { return 0.0; }

bool Game::can_dismount_to(u32, const double[3], u32, float) const { return true; }

void Game::dismount_to(u32 row, const double at[3]) { snap_mob(row, at[0], at[1], at[2]); }

// ---------------------------------------------------------------------------- the tick of who sits on something

void Game::tick_passengers(u32) {}

void Game::ride_tick(u32, u32) {}

// ---------------------------------------------------------------------------- pushed

bool Game::pushable(u32 row) const { return living(row) || entity::is_hull(ents_.type[row]); }

// EntitySelector.pushableBy(but), of whom nobody is of a team: no spectator, and isPushable.
void Game::pushables_in(const world::Aabb& box, u32 but, std::vector<u32>& out) const {
    const double reach = static_cast<double>(push_half_width_);
    push_grid_.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                        push_cell_of(box.max[2] + reach), [&](u32 slot) {
                            const u32 row = ents_.by_slot(slot);
                            if (slot == but || (row < players_.size() && players_[row].spectator())) return;
                            if (pushable(row) && world::intersects(box, box_of(row))) out.push_back(slot);
                        });
}

// Entity.push(Entity), of who is asked to be pushed: a boat's and a cart's are their own.
void Game::push_by(u32 who, u32 by) {
    if (same_vehicle(who, by)) return;
    if (entity::is_boat(ents_.type[who])) return boat_pushed(who, by);
    if (entity::is_cart(ents_.type[who])) return cart_pushed(who, by);
    const double a[3] = {ents_.x[who], ents_.y[who], ents_.z[who]}, b[3] = {ents_.x[by], ents_.y[by], ents_.z[by]};
    double xa, za;
    if (!phys::push_impulse(a, b, xa, za)) return;
    if (!is_vehicle(who) && pushable(who)) push(who, -xa, 0.0, -za);
    if (!is_vehicle(by) && pushable(by)) push(by, xa, 0.0, za);
}

// ---------------------------------------------------------------------------- what a client says of it

void Game::on_player_input(u32 pi, u8 flags) {
    Player& p = players_[pi];
    p.input = flags;
    p.shift = (flags & sb::PlayerInput::kShift) != 0;
    ents_.set_shared_flag(pi, entity::shared_flag::kShiftKeyDown, p.shift);  // Entity.setShiftKeyDown
}

void Game::on_move_vehicle(u32, const sb::MoveVehicle&) {}

// START_RIDING_JUMP: "if (player.getControlledVehicle() instanceof PlayerRideableJumping vehicle) { int data = packet.getData();
// if (vehicle.canJump() && data > 0) vehicle.handleStartJump(data) }"; STOP_RIDING_JUMP; OPEN_INVENTORY: "if (player.getVehicle()
// instanceof HasCustomInventoryScreen vehicle) vehicle.openCustomInventoryScreen(player)".
void Game::on_riding_command(u32 pi, const sb::PlayerCommand& c) {
    if (c.action == sb::PlayerCommand::kOpenInventory) {
        const u32 vehicle = vehicle_of(pi);
        if (vehicle == kNone) return;
        if (entity::is_boat(ents_.type[vehicle])) {
            if (holds_.find(ents_.slot[vehicle])) open_hold(pi, vehicle);
        } else {
            open_horse_inventory(pi, vehicle);
        }
        return;
    }
    const u32 vehicle = controlled_vehicle(pi);
    if (vehicle == kNone || !entity::is_horse(ents_.type[vehicle])) return;
    const bool camel = entity::is_camel(ents_.type[vehicle]);
    if (c.action == sb::PlayerCommand::kStopRidingJump) return camel ? mount_jump_ends(vehicle) : horse_jump_ends(vehicle);
    const i32 power = static_cast<i32>(c.data);
    if (power <= 0 || !(camel ? mount_jumps(vehicle) : horse_jumps(vehicle))) return;
    camel ? mount_jump(vehicle, power) : horse_jump(vehicle, power);
}

void Game::send_passengers(u32 pi, u32 vehicle) { tracker_.write_passengers(vehicle, *out_[pi]); }

}  // namespace server
