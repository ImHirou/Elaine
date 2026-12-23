// SPDX-License-Identifier: GPL-3.0-or-later
// What a ghast and a happy ghast have in common (docs/conventions/mob-ai.md, "A class's hooks"): where they float to, how they
// are pushed there, which way they are turned - as arithmetic, which a test asks without a game, and as the game's
// (server/mobs/mob_ghast.cpp; what is a happy ghast's alone: mob_happy_ghast.cpp).
#pragma once

#include "ai/random.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/own/ghasts.hpp"

namespace server {

namespace ghasts {

// Ghast.faceMovementDirection: yRot of who is turned the way (x, z) - "-(float) Mth.atan2(x, z) * 57.295776f".
float facing(double x, double z);

// HappyGhast.HappyGhastLookControl.tick, of one that stays where it is: to the nearest of the four ways a block has -
// "getYRot() - Mth.wrapDegrees90(getYRot())".
float squared_up(float yaw);

// Ghast.RandomFloatAroundGoal.getSuitableFlyToPosition(mob, distanceToBlocks): within sixteen blocks of it every way, and within
// its home, where it has one; `near` over nought: in the air, with something fewer blocks than that from it in one of the six
// directions. The first of 64 draws that will do - and else the last one, which is no higher than the mob then, where it is over
// what stops something in its column.
void float_target(const world::Dimension& w, const ai::Self& self, i32 near, ai::Random random, double out[3]);

// Ghast.GhastMoveControl.tick, of one that nothing stops: every so many ticks of its way (`duration`: two to six, drawn) it is
// pushed on, by five thirds of its `flying_speed` - as long as all of that way is free (phys::way_is_free), and else it wants to
// go nowhere any more. `vel`: its velocity.
void push_on(ai::Mind& m, const ai::Self& self, const phys::World& w, const phys::Kind& body, const phys::StraightWay& how,
             double flying_speed, ai::Random random, i32& duration, double vel[3]);

}  // namespace ghasts

struct Ghasts;
template <>
struct ClassCode<Ghasts> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    // ---- of both
    static void push_on(T& t, const phys::StraightWay& how, i32& duration);
    static void face_movement(T& t);
    static bool float_around_can_use(T& t, const Row& row, void* state);
    static void float_around_start(T& t, const Row& row, void* state);

    // ---- a ghast's
    static void made(Game& g, ai::Mind& m);
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag);
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all);
    static void ghast_move_control(T& t);
    static bool about_as_high(const T& t, u32 who);
    static bool shoot_can_use(T& t, const Row& row, void* state);
    static void shoot_start(T& t, const Row& row, void* state);
    static void shoot_stop(T& t, const Row& row, void* state);
    static void shoot_tick(T& t, const Row& row, void* state);
    static void shoot(T& t, u32 target);
    static bool reflected_fireball(const Game& g, const entity::DamageSource& source);
    static bool vulnerable(const Game& g, u32 row, const entity::DamageSource& source);
    static bool invulnerable(const Game& g, u32 row, const entity::DamageSource& source);
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage);

    // ---- a happy ghast's (mob_happy_ghast.cpp)
    static bool young(const Game& g, u32 row);
    static HappyGhastOwn& happy(const Game& g, u32 row);
    static bool stays_still(const Game& g, u32 row);
    static void set_still(Game& g, u32 row, i32 timeout);
    static void among_walls(Game& g, u32 row);
    static bool somebody_above(Game& g, u32 row);
    static void aged(Game& g, u32 row, bool was_baby);
    static void new_navigation(Game& g, ai::Mind& m, u8 kind);
    static bool before(Game& g, u32 slot, u32& row, ai::Mind& m);
    static bool brain_ticks(const Game& g, u32 row);
    static void step(T& t);
    static void restrict_it(T& t);
    static void move_control(T& t);
    static void look_control(T& t);
    static bool turn_body(Game& g, u32 row, ai::Mind& m, ai::Self& self, double x0, double z0);
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m);
    static bool in_clouds(const Game& g, u32 row);
    static void heals(Game& g, u32 row);
    static u32 ambient(Game& g, u32 row, const ai::Mind& m, u32 sound);
    static u32 hurt_sound(const Game& g, u32 row, const entity::DamageSource& source, bool death, u32 sound);
    static float volume(const Game& g, u32 row, float volume);
    static i32 ambient_interval(const Game& g, u32 row, i32 interval);
    static float walk_value(const T& t, proto::BlockPos pos);
    static bool solid(const Game& g, u32 row, u32 other);
    static void happy_loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag);
    static void happy_write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all);
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used);
    static void ridden(Game& g, u32 row, u32 driver);
    static void boarded(Game& g, u32 row, u32 rider);
    static void got_off(Game& g, u32 row, u32 rider);
    static void leads(Game& g, u32 row, u32 led);
    static void pulled(Game& g, u32 row, ai::Mind& m);
    static bool happy_float_can_use(T& t, const Row& row, void* state);
    static bool tempt_can_use(T& t, const Row& row, void* state);
    static void tempt_stop(T& t, const Row& row, void* state);
    static void tempt_tick(T& t, const Row& row, void* state);
    // ...and of its Brain, while it is young
    static void sense_followable(T& t);
    static void panic_tick(T& t, const mobs::BehaviorRow& row, void* state);
    static void follow_food_tick(T& t, const mobs::BehaviorRow& row, void* state);
    static bool follow_trigger(T& t, const mobs::BehaviorRow& row, void* state);
};

}  // namespace server
