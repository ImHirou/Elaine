// SPDX-License-Identifier: GPL-3.0-or-later
// A squid and a glow squid (docs/conventions/mob-ai.md, "A class's hooks"): it goes by strokes - a way is drawn, and is its
// velocity while its arms close; while they open it slows -, away from who hurt it, and leaves ink behind; on land it falls, and
// lies. A glow squid that somebody hurt is dark for five seconds.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Squid (its constructor, aiStep, hurtServer, rotateVector, spawnInk, getSquirtSound, getInkParticle, hasMovementVector,
//     getDefaultGravity, finalizeSpawn), Squid.SquidRandomMovementGoal, Squid.SquidFleeGoal;
//   GlowSquid (aiStep, hurtServer, setDarkTicks, add / readAdditionalSaveData)
// - and elsewhere: travel (Kind::drifts, src/phys), the air it has on land (Game::gasp), where it spawns (gen_spawning), its size
// as a young one (gen_mobs `baby`), its sounds and its loot (their tables).
//
// What is NOT here, for nobody on a server is told: its arms' angle and how it rolls (tentacleAngle, zBodyRot, rotateSpeed), the
// bubbles of one that flees and the glow of a glow squid ("level().addParticle": a client's).
#include <bit>
#include <cmath>

#include "ai/control.hpp"
#include "phys/mth.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/own/squids.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;
namespace attr = entity::attr;
namespace squid = ai::squid;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr double kGravity = 0.08;    // Squid.getDefaultGravity
constexpr u8 kResetsTentacles = 19;  // EntityEvent: "if (id == 19) tentacleMovement = 0.0f"
constexpr i32 kDarkTicks = 100;      // GlowSquid.hurtServer

}  // namespace

struct Squid;
template <>
struct ClassCode<Squid> {
    using Row = mobs::GoalRow;
    using T = Game::MobTick;

    static void made(Game& g, ai::Mind& m) {
        own<SquidOwn>(m, mobs::kClassSquid).stroke.speed = squid::drawn_speed(g.random_float());
    }

    // LivingEntity.tick turns the body (tickHeadTurn) behind its aiStep, of which a squid's own turns it as well: `after` does
    // both, in that order. Here only where its tick began is noted.
    static bool turn_body(Game&, u32, ai::Mind& m, ai::Self&, double x0, double z0) {
        SquidOwn& o = own<SquidOwn>(m, mobs::kClassSquid);
        o.from[0] = x0, o.from[1] = z0;
        return true;
    }

    // Squid.aiStep, behind super's. In water it goes by its strokes (ai/squid.hpp) and turns to where it goes; on land nothing
    // carries it on, it falls - or an effect lifts it - and tips over.
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        SquidOwn& o = own<SquidOwn>(m, mobs::kClassSquid);
        squid::Stroke& stroke = o.stroke;
        entity::Store& e = g.ents_;
        stroke.x_body_rot_o = stroke.x_body_rot;
        stroke.body_yaw_o = m.body_yaw;  // (LivingEntity.baseTick; nothing of this tick has turned it since)
        if (UNLIKELY(squid::goes_on(stroke))) {
            if (g.random_int(10) == 0) stroke.speed = squid::drawn_speed(g.random_float());
            g.entity_event(row, kResetsTentacles);
        }
        const phys::Body& body = g.movers_[slot].body;
        const double was[3] = {e.vx[row], e.vy[row], e.vz[row]};
        double v[3] = {was[0], was[1], was[2]};
        const float yaw = e.yaw[row];
        if (LIKELY(body.in_water)) {
            squid::pushes(stroke, o.way, v);
            squid::turns(stroke, v, m.body_yaw);
            if (LIKELY(std::isfinite(m.body_yaw))) e.yaw[row] = m.body_yaw;  // "setYRot(yBodyRot)"
        } else {
            // "yd = 0.05 * (double) (getEffect(MobEffects.LEVITATION).getAmplifier() + 1)", or "yd -= getGravity()"; then
            // "setDeltaMovement(0.0, yd * (double) getAirDrag(), 0.0)".
            const double yd =
                body.levitation ? 0.05 * static_cast<double>(body.levitation) : v[1] - (body.no_gravity ? 0.0 : kGravity);
            const float drag = phys::modified_friction(0.98f, static_cast<float>(e.attrs.value(slot, attr::kAirDragModifier)));
            v[0] = 0.0, v[1] = yd * static_cast<double>(drag), v[2] = 0.0;
            stroke.x_body_rot = stroke.x_body_rot + (-90.0f - stroke.x_body_rot) * 0.02f;
        }
        e.vx[row] = v[0], e.vy[row] = v[1], e.vz[row] = v[2];

        // BodyRotationControl.clientTick, by the yRot it has now.
        ai::Self self{};
        self.x = e.x[row], self.z = e.z[row];
        self.yaw = e.yaw[row], self.head_yaw = e.head_yaw[row];
        self.max_head_y = mobs::kMobs[mobs::kMobOf[m.type]].max_head_y;
        ai::body_rotation(m, self, o.from[0], o.from[1], UNLIKELY(e.mounted(row)) && g.carries_mob(row));
        e.head_yaw[row] = self.head_yaw;
        return v[0] != was[0] || v[1] != was[1] || v[2] != was[2] || std::bit_cast<u32>(e.yaw[row]) != std::bit_cast<u32>(yaw);
    }

    // Squid.hurtServer: "if (super.hurtServer(level, source, damage) && getLastHurtByMob() != null) { spawnInk(); return true; }
    // return false" - so what hurts it and is nobody's (a fall, the air, an arrow out of a dispenser) is told that it did not.
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        const u32 slot = g.ents_.slot[row];
        if (!g.hurt_living(row, source, damage)) return false;
        if ((row = g.ents_.by_slot(slot)) == kNone || g.last_hurt_by_mob(row) == kNone) return false;
        spawn_ink(g, row);
        return true;
    }

    // Squid.spawnInk: it is heard, and thirty drops go out behind it - each a packet of its own, of a particle that flies (a
    // count of nought: what stands in the place of its spread is its velocity).
    static void spawn_ink(Game& g, u32 row) {
        const entity::Store& e = g.ents_;
        const ai::Mind* const m = g.mind_of(e.slot[row]);
        if (!m) return;
        const bool glows = e.type[row] == entity_type::kGlowSquid;
        g.make_sound(row, glows ? gen::sound::kEntityGlowSquidSquirt : gen::sound::kEntitySquidSquirt);
        const squid::Turned turned(own<SquidOwn>(*m, mobs::kClassSquid).stroke);
        double at[3] = {0.0, -1.0, 0.0};
        turned(at);
        at[0] += e.x[row], at[1] += e.y[row], at[2] += e.z[row];
        const float least = g.age_of(row) < 0 ? 0.1f : 0.3f;
        const u32 ink = glows ? gen::particle::kGlowSquidInk : gen::particle::kSquidInk;
        for (u32 i = 0; i < 30; ++i) {
            const double x = static_cast<double>(g.random_float()) * 0.6 - 0.3;
            const double z = static_cast<double>(g.random_float()) * 0.6 - 0.3;
            double way[3] = {x, -1.0, z};
            turned(way);
            const double far = static_cast<double>(least + g.random_float() * 2.0f);
            g.send_particles(ink, at[0], at[1] + 0.5, at[2], 0, way[0] * far, way[1] * far, way[2] * far, 0.10000000149011612);
        }
    }

    // ---- SquidRandomMovementGoal: "canUse() { return true; }"
    static bool drifts_can_use(T&, const Row&, void*) { return true; }

    // One that nobody has been near for a hundred ticks goes nowhere; else it has another way now and then - one look in
    // twenty-five -, and where it has none or is on land with every look.
    static void drifts_tick(T& t, const Row&, void*) {
        double* const way = own<SquidOwn>(t.mind, mobs::kClassSquid).way;
        if (t.mind.no_action_time > 100) {
            way[0] = way[1] = way[2] = 0.0;
            return;
        }
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(50))) != 0 && t.self.in_water &&
            way[0] * way[0] + way[1] * way[1] + way[2] * way[2] > squid::kLeast)  // hasMovementVector
            return;
        const double angle = static_cast<double>(t.next_float() * 6.2831855f);
        way[0] = static_cast<double>(phys::mth_cos(angle) * 0.2f);
        way[1] = static_cast<double>(-0.1f + t.next_float() * 0.2f);
        way[2] = static_cast<double>(phys::mth_sin(angle) * 0.2f);
    }

    // ---- SquidFleeGoal: in water, from whoever hurt it within a hundred ticks and is within ten blocks
    static bool flee_can_use(T& t, const Row&, void*) {
        if (!t.self.in_water) return false;
        const u32 by = t.g.last_hurt_by_mob(t.row);
        return by != kNone && distance_sqr(t, by) < 100.0;
    }
    static double distance_sqr(const T& t, u32 other) {
        const entity::Store& e = t.g.ents_;
        const double dx = t.self.x - e.x[other], dy = t.self.y - e.y[other], dz = t.self.z - e.z[other];
        return dx * dx + dy * dy + dz * dz;
    }

    // Away from who hurt it (squid::flees), where as far on once there is water or air.
    static void flee_tick(T& t, const Row&, void*) {
        const u32 by = t.g.last_hurt_by_mob(t.row);
        if (by == kNone) return;
        const entity::Store& e = t.g.ents_;
        const double to[3] = {t.self.x - e.x[by], t.self.y - e.y[by], t.self.z - e.z[by]};
        const world::BlockState there =
            t.env.blocks.block(floor_int(t.self.x + to[0]), floor_int(t.self.y + to[1]), floor_int(t.self.z + to[2]));
        const bool air = world::is_air(there);
        if (!world::holds_water(there) && !air) return;
        squid::flees(to, air, own<SquidOwn>(t.mind, mobs::kClassSquid).way);
    }

    // ---- GlowSquid
    static i32 dark_ticks(const Game& g, u32 row) {
        return static_cast<i32>(g.ents_.shown(row, ed::glow_squid::kDarkTicksRemaining));
    }
    // GlowSquid.aiStep: "super.aiStep(); int darkTicks = getDarkTicksRemaining(); if (darkTicks > 0) setDarkTicks(darkTicks -
    // 1)".
    static bool glow_after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        const bool stirs = after(g, slot, row, m);
        if (const i32 dark = dark_ticks(g, row); UNLIKELY(dark > 0))
            g.ents_.set_shown(row, ed::glow_squid::kDarkTicksRemaining, dark - 1);
        return stirs;
    }
    // GlowSquid.hurtServer: "boolean hurt = super.hurtServer(level, source, damage); if (hurt) setDarkTicks(100); return hurt" -
    // of a squid's answer: of a hit that is somebody's.
    static bool glow_hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        const u32 slot = g.ents_.slot[row];
        if (!hurt(g, row, source, damage)) return false;
        if ((row = g.ents_.by_slot(slot)) != kNone) g.ents_.set_shown(row, ed::glow_squid::kDarkTicksRemaining, kDarkTicks);
        return true;
    }
    static void glow_loaded(Game& g, u32 row, ai::Mind&, const nbt::Tag& tag) {
        g.ents_.set_shown(row, ed::glow_squid::kDarkTicksRemaining, int_or(tag, "DarkTicksRemaining", 0));
    }
    static void glow_write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) {
        if (const i32 dark = dark_ticks(g, row); all || dark != 0) w.put_int("DarkTicksRemaining", dark);
    }
};

using SquidCode = ClassCode<Squid>;

constinit const ClassHooks kHooksSquid = {
    .turn_body = SquidCode::turn_body, .after = SquidCode::after, .hurt = SquidCode::hurt, .made = SquidCode::made};
constinit const ClassHooks kHooksGlowSquid = {.after = SquidCode::glow_after,
                                              .hurt = SquidCode::glow_hurt,
                                              .loaded = SquidCode::glow_loaded,
                                              .write = SquidCode::glow_write};

constinit const GoalOps kGoalOpsSquidRandomMovement = {.can_use = SquidCode::drifts_can_use, .tick = SquidCode::drifts_tick};
// (fleeTicks, which start sets back, is counted for its bubbles alone.)
constinit const GoalOps kGoalOpsSquidFlee = {.can_use = SquidCode::flee_can_use, .tick = SquidCode::flee_tick};

}  // namespace server
