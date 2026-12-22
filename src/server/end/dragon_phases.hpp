// SPDX-License-Identifier: GPL-3.0-or-later
// The phases of the dragon (26.3: boss.enderdragon.phases.*): what it is about, and where it wants to be for it. A phase is
// one of server/end/end.hpp's dragon_phase, what it keeps Dragon::Phase; the functions here are its class's methods, by phase
// (server/end/dragon_phases.cpp).
#pragma once

#include "server/game.hpp"

namespace server {

struct DragonPhases {
    // EnderDragonPhaseManager.setPhase: the one it is in ends, the other begins - unless it is in that already.
    static void set(Game& g, Dragon& d, u8 phase);
    // DragonPhaseInstance.doServerTick of the phase it is in. (May make an entity - a fireball, a cloud -: rows move.)
    static void tick(Game& g, Dragon& d);
    // ...onHurt: what of a hit it takes
    static float on_hurt(Game& g, const Dragon& d, const entity::DamageSource& source, float damage);
    // ...onCrystalDestroyed. `player`: who did it, or was nearest (kNoRow: nobody)
    static void crystal_destroyed(Game& g, Dragon& d, u32 player);
    // ...getFlySpeed, getTurnSpeed
    static float fly_speed(u8 phase);
    static phys::DragonTurn turn(u8 phase) {
        return phase == dragon_phase::kLanding ? phys::DragonTurn::kLanding : phys::DragonTurn::kFlying;
    }
    // EnderDragon.canAttack, of a player.
    static bool may_be_attacked(const Game& g, u32 player);

  private:
    using Phase = Dragon::Phase;
    static constexpr u32 kNoRow = ~0u;
    static void begin(Dragon& d, u8 phase);
    static void end(Game& g, Dragon& d, u8 phase);

    // What the phases ask of the level.
    static u32 row_of(const Game& g, const Dragon& d) { return g.ents_.by_slot(d.slot); }
    static i32 surface(const Game& g, i32 x, i32 z, bool leaves);
    static proto::BlockPos podium(const Game& g, bool leaves = false);
    static bool sees(Game& g, Dragon& d, u32 player);
    static u32 nearest_player(Game& g, Dragon& d, const double at[3], double range, bool line_of_sight, double within_y = -1.0);
    static double distance_sqr(const Game& g, const Dragon& d, const double to[3]);
    static bool target_reached(const Game& g, const Dragon& d);
    static u32 closest_node(Game& g, Dragon& d);
    static u32 closest_node_to(const Game& g, const Dragon& d, double x, double y, double z);
    static void find_path(Game& g, Dragon& d, u32 from, u32 to, const proto::BlockPos* last);
    static u32 ring_node(const Game& g, const Dragon& d, i32 node, bool outer);
    static u32 next_on_ring(Game& g, const Dragon& d, u32 from, bool& clockwise, bool outer);
    static void to_next_node(Game& g, Dragon& d);
    static void look_vector(const Game& g, const Dragon& d, float yaw, float pitch, double out[3]);

    // A phase each.
    static void holding(Game& g, Dragon& d);
    static void holding_target(Game& g, Dragon& d);
    static void sees_target(const Game& g, Dragon& d, u32 player);
    static void strafe(Game& g, Dragon& d, u32 player);
    static void strafing(Game& g, Dragon& d);
    static void strafing_target(Game& g, Dragon& d);
    static void spit(Game& g, Dragon& d);
    static void approaching(Game& g, Dragon& d);
    static void approaching_target(Game& g, Dragon& d);
    static void landing(Game& g, Dragon& d);
    static void taking_off(Game& g, Dragon& d);
    static void flaming(Game& g, Dragon& d);
    static void scanning(Game& g, Dragon& d);
    static void charging(Game& g, Dragon& d);
    static void dying(Game& g, Dragon& d);
};

}  // namespace server
