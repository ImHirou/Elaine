// SPDX-License-Identifier: GPL-3.0-or-later
// What hops (server/mobs/mob_cubes.cpp): what others ask of a slime, a magma cube and a sulfur cube, and how one is made.
#pragma once

#include "server/mobs/class_hooks.hpp"

namespace server {

struct Cubes;
template <>
struct ClassCode<Cubes> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;
    static constexpr i32 kMinSize = 1, kMaxSize = 127;  // AbstractCubeMob.MIN_SIZE, MAX_SIZE

    // ---- how large one is (ID_SIZE)
    static bool is_cube(u32 type);                // "instanceof AbstractCubeMob"
    static i32 size(const Game& g, u32 row);      // getSize, of one that is
    static PoseSize scaled(u32 type, i32 size);   // getDefaultDimensions: of a type, that large
    static PoseSize box(const Game& g, u32 row);  // ...of one that is there
    static float scale(const Game& g, u32 row);   // ..."scale((float) getSize())"
    static PoseSize size_to_be(u32 type, const nbt::Tag& tag);
    // setSize(size, updateHealth), of its class. `size` is any int (a tag's).
    static void set_size(Game& g, u32 row, i32 size, bool heals);
    // "EntityTypes.SLIME.create(level, TRIGGERED); setSize(size, true); snapTo(x, y, z, random.nextFloat() * 360.0f, 0.0f)" - and
    // it is in the level. Its slot; kNone: there is none (in peace, or where no more entities fit).
    static u32 make(Game& g, u32 type, double x, double y, double z, i32 size);

    // ---- how one goes somewhere: Mob.lookAt(entity, 10.0f, 10.0f), of one whose eyes - or the middle of whose box - are (xd,
    // yd, zd) from its own; and of its CubeMobMoveControl, or of what it steers that has one, setWantedMovement and setDirection.
    static void look_at(ai::Self& self, double xd, double yd, double zd);
    static void wants(T& t, double speed_modifier);
    static void heads_for(T& t, float yaw, bool aggressive);
    // How the head is turned of one that nobody has turned, which is as LivingEntity's constructor leaves it:
    // "setYRot(random.nextFloat() * 6.2831855f); yHeadRot = getYRot()" - degrees, and so all but south. "snapTo(..)", which puts
    // whoever comes by itself or of another where it is to be, turns no head - and with that goes all of it, once it is said to
    // be of another size than the smallest (onSyncedDataUpdated). `comes_by_itself`: ahead of its finalizeSpawn; of nobody else.
    static void head_as_made(Game& g, u32 row);
    static void comes_by_itself(Game& g, u32 slot, SpawnReason reason);

    // ---- its tick, and what is about it: the hooks of AbstractCubeMob (each the port of the method it is named for there)
    static void made(Game& g, ai::Mind& m);
    static void body(const Game& g, u32 row, phys::Kind& k);
    static void move_control(T& t);
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m);
    static float volume(const Game& g, u32 row, float volume);
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason);
    static void loading(Game& g, u32 row, const nbt::Tag& tag);
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag);
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all);
    static void removed(Game& g, u32 slot, bool leaves);
    static void touched(Game& g, u32 row, u32 pi);
    static void pushed(Game& g, u32 row, u32 by);
    // ...and of a slime and a magma cube alone
    static u32 hurt_sound(const Game& g, u32 row, const entity::DamageSource& source, bool death, u32 sound);
    static i32 experience(Game& g, u32 row, i32 points);
    static float brightness(const Game& g, u32 row);

    // ---- its goals
    static bool float_can_use(T& t, const Row& row, void* state);
    static void float_tick(T& t, const Row& row, void* state);
    static bool turn_can_use(T& t, const Row& row, void* state);
    static void turn_tick(T& t, const Row& row, void* state);
    static bool jump_can_use(T& t, const Row& row, void* state);
    static void jump_tick(T& t, const Row& row, void* state);
    static bool attack_can_use(T& t, const Row& row, void* state);
    static bool attack_can_continue(T& t, const Row& row, void* state);
    static void attack_start(T& t, const Row& row, void* state);
    static void attack_tick(T& t, const Row& row, void* state);
    static bool near_its_height(const T& t, u32 who);  // (whom a slime and a magma cube look for)

  private:
    static bool may_hurt(const Game& g, u32 row);
    static void deal_damage(Game& g, u32 row, u32 target);
    static u32 jump_sound(const Game& g, u32 row);
    static u32 squish_sound(const Game& g, u32 row);
    static float jump_pitch(Game& g, u32 row);
};
using CubeCode = ClassCode<Cubes>;

}  // namespace server
