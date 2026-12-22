// SPDX-License-Identifier: GPL-3.0-or-later
// How the dragon of the end flies: what of EnderDragon.aiStep (26.3) is arithmetic - the turn towards where it wants to be, its
// speed, and where its eight parts are for it -, and DragonFlightHistory, by which its neck and its tail follow the way it
// came. Pure, like the rest of src/phys, and held to a vanilla server's flights bit for bit (tests/unit/dragon_test.cpp; how
// they are recorded: tools/vanilla/mob_probe.py, "flights"). What it wants, whom it hits and what it breaks is the game's:
// server/end/dragon.cpp.
#pragma once

#include "phys/physics.hpp"

namespace phys {

// DragonFlightHistory: how high it was and how it was turned, sixty-four ticks back. The first is written into all of them.
struct FlightHistory {
    struct Sample {
        double y = 0;
        float yaw = 0;
    };
    Sample samples[64];
    i32 head = -1;

    void record(double y, float yaw) {
        if (head < 0)
            for (Sample& s : samples) s = {y, yaw};
        if (++head == 64) head = 0;
        samples[head] = {y, yaw};
    }
    const Sample& get(i32 delay) const { return samples[(head - delay) & 63]; }
};

// EnderDragon.subEntities: how large each is (EnderDragonPart.size), in their order - the head, the neck, the body, three of
// the tail, the two wings.
inline constexpr u32 kDragonParts = 8;
struct PartSize {
    float width, height;
};
inline constexpr PartSize kDragonPart[kDragonParts] = {{1.0f, 1.0f}, {3.0f, 3.0f}, {5.0f, 3.0f}, {2.0f, 2.0f},
                                                       {2.0f, 2.0f}, {2.0f, 2.0f}, {4.0f, 2.0f}, {4.0f, 2.0f}};

// What of an EnderDragon its flight reads and writes, beside its place, its velocity and its turn.
struct DragonBody {
    FlightHistory history;              // flightHistory
    float yaw_speed = 0;                // yRotA
    bool in_wall = false;               // inWall: what stopped one of its parts in the tick before slows it
    double part[kDragonParts][3] = {};  // where each part is. (Until its first flight: at (0, 0, 0), where Entity puts them.)
};

// How sharply it turns (DragonPhaseInstance.getTurnSpeed): every phase but one the more slowly the faster it goes; as it
// lands (DragonLandingPhase) it does not mind.
enum class DragonTurn : u8 { kFlying, kLanding };

// aiStep, of a dragon that has somewhere to be ("targetLocation != null"): turned towards `target`, sped up along its way and
// moved - through whatever is there (noPhysics) -, and what is left of its velocity. `fly_speed`: the phase's getFlySpeed, how
// steeply it may climb. `yaw`: Entity.yRot.
void dragon_fly(Motion& m, float& yaw, DragonBody& d, const double target[3], float fly_speed, DragonTurn turn);

// aiStep's tail, the parts put where the dragon is by now. It is in two, because between them the dragon strikes with its
// wings as they are now, and with its head and its neck as they still are: first the body and the wings,
void dragon_place_wings(const double pos[3], float yaw, DragonBody& d);
// ...then the head, the neck and the tail. `sits`: DragonPhaseInstance.isSitting - its head is a block lower then
// (getHeadYOffset), and else as much higher as it has sunk.
void dragon_place_rest(const double pos[3], float yaw, DragonBody& d, bool sits);

// EnderDragonPart.getBoundingBox.
inline world::Aabb dragon_part_box(const DragonBody& d, u32 part) {
    return world::entity_box(d.part[part][0], d.part[part][1], d.part[part][2], kDragonPart[part].width,
                             kDragonPart[part].height);
}

}  // namespace phys
