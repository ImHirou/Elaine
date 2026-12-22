// SPDX-License-Identifier: GPL-3.0-or-later
// How a cart runs: OldMinecartBehavior and what of AbstractMinecart (26.3) it goes by, in vanilla's own expressions - it is right
// when it gives vanilla's bits (docs/conventions/physics.md). Pure: who sits in it, what it carries, what an activator rail does
// to it and whom it meets are the game's (server/entities/minecarts.cpp). NewMinecartBehavior is an experiment's
// (FeatureFlags.MINECART_IMPROVEMENTS) that is off, and is not here; nor is the game rule max_minecart_speed, which it alone
// reads.
//
// A tick of one, and what the game does between:
//   cart_begin    is it under the world (checkBelowWorld); kGone: it is
//   cart_run      gravity, and moveAlongTrack where a rail is under it, else comeOffTrack
//                 ... the rail it is on may be an activator (activateMinecart)
//   cart_settle   the blocks it is in, once more, and which way it is turned
//                 ... it pushes and takes in who is beside it (pushAndPickupEntities)
//   cart_end      the fluids about it, the lava it is in
#pragma once

#include "phys/physics.hpp"

namespace phys {

// AbstractMinecart: kMinecart, on wheels. And in water, where it hardly falls ("isInWater() ? 0.005 : 0.04").
inline constexpr Kind kCart = [] {
    Kind k = kMinecart;
    k.on_wheels = true;
    return k;
}();
inline constexpr Kind kCartInWater = [] {
    Kind k = kCart;
    k.gravity = 0.005;
    return k;
}();
inline constexpr Kind kCartOnRails[2] = {[] {
                                             Kind k = kCart;
                                             k.on_rails = true;
                                             return k;
                                         }(),
                                         [] {
                                             Kind k = kCartInWater;
                                             k.on_rails = true;
                                             return k;
                                         }()};
inline const Kind& cart_kind(const Body& b) { return b.in_water ? kCartInWater : kCart; }

// What its class makes of its speed (applyNaturalSlowdown, getMaxSpeed).
enum class CartSort : u8 {
    kPlain,    // AbstractMinecart: 0.96 of it is kept a tick, 0.997 with somebody in it
    kHolds,    // AbstractMinecartContainer: `keep`, by how full it is
    kFurnace,  // MinecartFurnace: half as fast at the most, and pushed on by its fire
};

// What a run asks of the cart beside its body, and what it leaves.
struct CartRun {
    CartSort sort = CartSort::kPlain;
    bool ridden = false;           // isVehicle()
    double intent[3] = {0, 0, 0};  // getLastClientMoveIntent of who sits in it first, if that is a player (move_intent)
    float keep = 0.98f;            // kHolds: 0.98f, and a thousandth for each of the fifteen signals it does not give (hold_keep)
    double push[3] = {0, 0, 0};    // kFurnace: MinecartFurnace.push - and what it is by then
    // ---- what came of it
    bool on_rails = false;        // onRails
    i32 rail[3] = {0, 0, 0};      // the block it was on as this tick began (getCurrentBlockPosOrRailBelow)
    world::BlockState state = 0;  // ...and what that was
    u8 pricks = 0;                // how often a cactus pricked it: every look at the blocks it is in is a prick
};

// MinecartFurnace.getMaxSpeed, OldMinecartBehavior's: how far a move takes it along an axis.
double cart_max_speed(CartSort sort, bool in_water);
// AbstractMinecartContainer.applyNaturalSlowdown: "0.98f", and, unless its loot is still to be rolled, "(float) (15 - signal) *
// 0.001f" more.
inline float hold_keep(bool unrolled, u32 signal) {
    float keep = 0.98f;
    if (!unrolled) keep = keep + static_cast<float>(15 - static_cast<i32>(signal)) * 0.001f;
    return keep;
}
// ServerPlayer.getLastClientMoveIntent: `keys` as ServerboundPlayerInputPacket has them (forward 1, backward 2, left 4, right 8),
// `yaw` its own.
void move_intent(u8 keys, float yaw, double out[3]);

Fate cart_begin(World& w, const Motion& m);
void cart_run(World& w, Motion& m, Body& b, CartRun& run);
// `from`: where it was as its tick began (xo, zo); `yaw0`: how it was turned then (yRotO). `yaw`, `flipped`: as they are, and as
// they are left.
void cart_settle(World& w, Motion& m, Body& b, CartRun& run, const double from[3], float yaw0, float& yaw, bool& flipped);
// Whether it is in lava, which burns it (lavaHurt, the game's: Body::lava_hurts counts it).
void cart_end(World& w, Motion& m, Body& b);

// AbstractMinecart.push(Entity) and pushOtherMinecart: what "a.push(b)" adds to either. `furnace`: isFurnace.
struct CartPush {
    double pos[3], vel[3];
    float yaw;
    bool furnace;
};
// Of one that is no cart: false, and nothing, where they stand in each other; else (xa, za), which is taken off the cart and a
// quarter of it given to the other.
bool cart_push(const double cart[3], const double other[3], double& xa, double& za);
// Of two: the velocities they are left with, in `cart.vel` and `other.vel`. False: nothing is done to either.
bool cart_push_cart(CartPush& cart, CartPush& other);

// OldMinecartBehavior.getPos: where on its rail a cart at (x, y, z) runs. False: there is no rail.
bool cart_pos(const World& w, double x, double y, double z, double out[3]);

}  // namespace phys
