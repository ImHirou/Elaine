// SPDX-License-Identifier: GPL-3.0-or-later
// Riding: who sits on whom - Entity.vehicle and Entity.passengers -, by entity slot beside the entity table; and what a boat
// and a cart show of themselves (Hull). docs/conventions/riding.md.
//
// Nearly no entity rides or is ridden, so nothing of this is a column: who does has a record, and one bit of its flags
// (flag::kMounted) says so to whoever walks the table - the tick, the tracker, a hit. Everybody else pays that bit.
//
// The order of the passengers is vanilla's, and is seen: the first steers, sits in front, is told first (a player goes in
// front of whoever is there and is none).
//
// Read it freely; what changes it is the game's (server/riding.cpp: Game::start_riding, Game::stop_riding), which is where what
// follows from it follows - where they sit, who is told, how they get off. Tick thread only.
#pragma once

#include <span>
#include <vector>

#include "base/types.hpp"
#include "entity/by_slot.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_RIDING_HPP

namespace entity {

// The classes of what is ridden, by entity type: AbstractBoat (a raft too, and those with a chest), AbstractMinecart, and
// AbstractHorse - a horse, a donkey, a mule, the dead ones, the llamas, and the camels.
constexpr bool is_boat(u32 type) { return proto::gen::riding::kRows[type].seat == proto::gen::riding::kSeatBoat; }
constexpr bool is_cart(u32 type) { return proto::gen::riding::kRows[type].seat == proto::gen::riding::kSeatCart; }
constexpr bool is_hull(u32 type) { return is_boat(type) || is_cart(type); }  // VehicleEntity: what has a Hull
constexpr bool is_horse(u32 type) { return proto::gen::riding::kRows[type].exit == proto::gen::riding::kExitHorse; }
constexpr bool is_llama(u32 type) {
    return type == proto::gen::entity_type::kLlama || type == proto::gen::entity_type::kTraderLlama;
}
constexpr bool is_chested_horse(u32 type) {  // AbstractChestedHorse
    return is_llama(type) || type == proto::gen::entity_type::kDonkey || type == proto::gen::entity_type::kMule;
}
// AbstractMinecart.getDefaultDisplayOffset, of its class.
constexpr i32 cart_offset(u32 type) {
    return type == proto::gen::entity_type::kChestMinecart ? 8 : type == proto::gen::entity_type::kHopperMinecart ? 1 : 6;
}

class Riding {
  public:
    static constexpr u32 kNobody = ~0u;

    bool none() const { return own_.none(); }  // nobody rides anything: asked once, before a pass over all there are
    // Entity.getVehicle: the slot of what it sits on, kNobody.
    u32 vehicle(u32 slot) const {
        const Own* o = own_.find(slot);
        return o ? o->vehicle : kNobody;
    }
    // Entity.getPassengers: their slots, in order. A view: gone with the next change of anybody's.
    std::span<const u32> passengers(u32 slot) const {
        const Own* o = own_.find(slot);
        return o ? std::span<const u32>(o->passengers) : std::span<const u32>{};
    }
    u32 first(u32 slot) const {  // getFirstPassenger
        const std::span<const u32> all = passengers(slot);
        return all.empty() ? kNobody : all[0];
    }
    // getPassengers().indexOf(who): its place on `vehicle`; -1: it does not sit there.
    i32 place(u32 vehicle, u32 who) const;
    u32 root(u32 slot) const;                // getRootVehicle: itself, of who rides nothing
    bool same_vehicle(u32 a, u32 b) const {  // isPassengerOfSameVehicle: one is on the other, or both on a third
        return a == b || (!none() && root(a) == root(b));
    }
    bool carries(u32 vehicle, u32 who) const;              // hasIndirectPassenger: on it, or on who is on it...
    void indirect(u32 slot, std::vector<u32>& out) const;  // getIndirectPassengers, each before those on it: put behind `out`

    // ---- written: by the game alone.
    // addPassenger: `in_front` - a player, where the first is none.
    void board(u32 who, u32 vehicle, bool in_front);
    void leave(u32 who);  // removePassenger: it sits on nothing
    // ServerEntity.sendChanges: is the list another than its viewers were last told? From here on they have been.
    bool take_change(u32 slot);
    void forget(u32 slot);  // its entity is gone (Store::destroy): nothing of it stays, on either side

  private:
    struct Own {
        u32 vehicle = kNobody;
        std::vector<u32> passengers;
        std::vector<u32> told;  // ServerEntity.lastPassengers
    };
    void drop_if_idle(u32 slot);
    BySlot<Own> own_;
};

// What a boat and a cart show of themselves: the synchronized values of VehicleEntity and of the classes below it, as they are
// made. Read by the tracker; written through Store::set_* (which tell who sees it).
struct Hull {
    i32 hurt = 0;                      // VehicleEntity.DATA_ID_HURT: for how many ticks it rocks
    i32 hurt_dir = 1;                  // DATA_ID_HURTDIR: to which side
    float damage = 0;                  // DATA_ID_DAMAGE: over forty it breaks
    bool paddles[2] = {false, false};  // AbstractBoat.DATA_ID_PADDLE_LEFT, _RIGHT
    i32 bubble_time = 0;               // DATA_ID_BUBBLE_TIME
    // AbstractMinecart.DATA_ID_CUSTOM_DISPLAY_BLOCK (0: none) and DATA_ID_DISPLAY_OFFSET (`offset_set`: a tag said it; else it is
    // cart_offset of its type); MinecartFurnace.DATA_ID_FUEL; MinecartCommandBlock.DATA_ID_COMMAND_NAME and DATA_ID_LAST_OUTPUT
    // (a component as a tag, type and payload; empty: none).
    u32 display_block = 0;
    i32 display_offset = 0;
    bool offset_set = false;
    bool fuel = false;
    std::vector<u8> command, last_output;
};

}  // namespace entity
