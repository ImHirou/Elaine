// SPDX-License-Identifier: GPL-3.0-or-later
// What boats and carts have in common (VehicleEntity, 26.3): made, hit and broken - and what one holds behind a screen
// (ContainerEntity: a boat with a chest, a cart with a chest or a hopper). What a boat does and what a cart does: boats.cpp,
// minecarts.cpp. docs/conventions/riding.md.
#include "server/entities/vehicles.hpp"

#include "server/game.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;

void Game::vehicle_made(u32 slot) {
    const u32 row = ents_.by_slot(slot), type = ents_.type[row];
    start_ticking(slot, gp::kEntity[type].mover);
    enter_push_grid(slot, ents_.x[row], ents_.z[row], entity_type::kInfo[type].width);
    if (entity::is_boat(type))
        boat_made(slot);
    else
        cart_made(slot);
}

void Game::vehicle_gone(u32 slot) {
    if (entity::is_boat(ents_.type[ents_.by_slot(slot)]))
        boat_gone(slot);
    else
        cart_gone(slot);
    holds_.drop(slot);
}

bool Game::hurt_vehicle(u32, const entity::DamageSource&, float) { return false; }

void Game::destroy_vehicle(u32 row, const entity::DamageSource&) { remove_entity(ents_.slot[row]); }

u32 Game::vehicle_item(u32) { return 0; }

// ---------------------------------------------------------------------------- what one holds

Hold& Game::make_hold(u32 slot, u8 size) {
    Hold& h = holds_.make(slot);
    h.size = size;
    return h;
}

void Game::unpack_hold(u32, u32) {}

bool Game::open_hold(u32, u32) { return false; }

void Game::hold_changed(u32) {}

void Game::drop_hold(u32) {}

void Game::read_hold_tag(nbt::Tag, u8, HoldTag&) {}

void Game::take_hold_tag(u32, HoldTag&&) {}

void Game::write_hold_tag(u32, nbt::Writer&) const {}

}  // namespace server
