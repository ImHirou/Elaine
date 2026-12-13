// SPDX-License-Identifier: GPL-3.0-or-later
// A mob's mind, the engine alone ('ai: idle', 'ai: walk'): what a tick of thought costs before the game is
// asked anything - no player looked for, no place worth weighed, no sound made.
//
//   idle  ten thousand minds with nothing to do, a tick each: the input decays, the selector looks on the
//         mob's even ticks - eight rows, as a cow has, of which three draw and none can be used - the
//         navigation counts a tick, the three controls and the body's rotation run. Millions of minds a
//         second: docs/conventions/mob-ai.md has the budget (50 ns a tick is twenty of them, with the game's part).
//   walk  one cow led along a straight line of sixty blocks and back, over and over: the navigation asked
//         every other tick (it hands back the path it has), a node passed now and then, the move control,
//         and the body moved by what the mind wants (phys::living_begin, living_move). Millions of ticks a
//         second - of which the body's own move is most.
#include <cmath>
#include <vector>

#include "ai/control.hpp"
#include "ai/navigation.hpp"
#include "ai/selector.hpp"
#include "bench.hpp"
#include "entity/attributes.hpp"
#include "proto/frame.hpp"
#include "world/generator.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace benchmark {

namespace {

// The goals of a cow that is after nothing, as far as an engine can play them: three of the eight draw when
// they are asked, and none can be used.
struct Nothing {
    u64 rng = 0x9E3779B97F4A7C15ull;
    ALWAYS_INLINE u32 draw() {
        rng ^= rng >> 12, rng ^= rng << 25, rng ^= rng >> 27;
        return static_cast<u32>((rng * 0x2545F4914F6CDD1Dull) >> 40);
    }
    bool can_use(u32 row) {
        if (row >= 5) return draw() == 0;  // (one time in sixteen million)
        return false;
    }
    bool can_continue(u32) { return false; }
    void start(u32) {}
    void stop(u32) {}
    void tick(u32) {}
};

}  // namespace

void mind_benchmarks() {
    if (!selected("ai: idle") && !selected("ai: walk")) return;
    world::FlatGenerator gen{-64, 24, world::FlatGenerator::default_layers(), 39};
    world::Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    for (i32 cx = -1; cx <= 6; ++cx)
        for (i32 cz = -1; cz <= 6; ++cz) dim.ticking(cx, cz);
    ai::PathScratch scratch;
    ai::PathPool pool;
    const u32 type = proto::gen::entity_type::kCow;
    const proto::gen::entity_type::Info& info = proto::gen::entity_type::kInfo[type];
    const double* base = entity::attr::kBase[entity::attr::kSupplierOf[type]];
    const auto self_at = [&](double x, double z) {
        ai::Self s{};
        s.x = x, s.y = -60.0, s.z = z;
        s.width = info.width, s.height = info.height, s.eye_height = info.eye_height;
        s.max_up_step = 0.6f;
        s.follow_range = 16.0f;
        s.movement_speed = base[entity::attr::kMovementSpeed];
        s.on_ground = true;
        s.max_fall = 3;
        s.malus = proto::gen::mobs::kMalus[proto::gen::mobs::kMalusRow[type]];
        s.who.somebody = true, s.who.bottom = -60.0;
        return s;
    };
    {
        // (FloatGoal, PanicGoal, BreedGoal, TemptGoal, FollowParentGoal, a stroll, a look at a player, a look about.)
        const ai::SelectorRow rows[8] = {{0, ai::kFlagJump, true},
                                         {1, ai::kFlagMove},
                                         {2, ai::kFlagMove | ai::kFlagLook, false, true, true},
                                         {3, ai::kFlagMove | ai::kFlagLook},
                                         {4, 0, false, true, true},
                                         {5, ai::kFlagMove},
                                         {6, ai::kFlagLook},
                                         {7, ai::kFlagMove | ai::kFlagLook, true}};
        constexpr u32 kMinds = 10000;
        std::vector<ai::Mind> minds(kMinds);
        std::vector<ai::Self> selves;
        for (u32 i = 0; i < kMinds; ++i) selves.push_back(self_at(8.5 + i % 64, 8.5 + i / 64 % 64));
        Nothing nothing;
        u64 tick = 0;
        bench("ai: idle, 10 000 minds a tick", kMinds, "M minds/s", [&] {
            ++tick;
            ai::NavEnv env{dim, scratch, pool, static_cast<i64>(tick)};
            for (u32 i = 0; i < kMinds; ++i) {
                ai::Mind& m = minds[i];
                ai::Self& self = selves[i];
                m.steer.xxa *= 0.98f, m.steer.zza *= 0.98f;
                ++m.no_action_time;
                if (((tick + i) & 1) == 0) ai::selector_tick(m.running[0], m.locked[0], m.disabled, rows, nothing);
                ai::nav_tick(m, self, env);
                ai::move_control(m, self, dim);
                ai::look_control(m, self);
                ai::jump_control(m);
                ai::body_rotation(m, self, self.x, self.z);
            }
            g_sink = minds[tick % kMinds].steer.zza != 0.0f;
        });
    }
    {
        const phys::Kind& kind = phys::living_kind(type);
        phys::Scratch phys_scratch;
        phys::World world{dim, phys_scratch};
        phys::Motion m{{8.5, -60.0, 40.5}, {0, 0, 0}};
        phys::Body b;
        ai::Mind mind;
        ai::nav_init(mind.nav, 64.0);
        float yaw = 0.0f, pitch = 0.0f, head = 0.0f;
        u64 tick = 0;
        i32 goal = 68;
        bench("ai: walk, a cow along a line", 1, "M ticks/s", [&] {
            ++tick;
            const double xo = m.pos[0], zo = m.pos[2];
            (void)phys::living_begin(world, kind, m, b);
            ai::Self self = self_at(m.pos[0], m.pos[2]);
            self.follow_range = 64.0f;
            self.yaw = yaw, self.pitch = pitch, self.head_yaw = head;
            self.on_ground = b.on_ground;
            mind.steer.xxa *= 0.98f, mind.steer.zza *= 0.98f;
            ai::NavEnv env{dim, scratch, pool, static_cast<i64>(tick)};
            if ((tick & 1) == 0) {
                if (std::fabs(m.pos[0] - (static_cast<double>(goal) + 0.5)) < 2.5)
                    goal = goal == 68 ? 8 : 68;  // there: back again
                ai::nav_move_to_entity(mind, self, env, {goal, -60, 40}, 1, 1.25);
            }
            ai::nav_tick(mind, self, env);
            ai::move_control(mind, self, dim);
            ai::look_control(mind, self);
            ai::jump_control(mind);
            yaw = self.yaw, pitch = self.pitch;
            phys::living_move(world, kind, m, b, mind.steer, yaw);
            self.x = m.pos[0], self.z = m.pos[2];
            ai::body_rotation(mind, self, xo, zo);
            head = self.head_yaw;
            b.needs_sync = b.sync_position = false, b.hurts = 0, b.landed = false;
            g_sink = static_cast<u64>(m.pos[0]);
        });
        ai::nav_stop(mind.nav, pool);
    }
}

}  // namespace benchmark
