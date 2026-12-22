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
//   led   a mob on a lead asks for a way to its holder in every tick (Leashable.closeRangeLeashBehaviour), and once it stands
//         where that way ends finds the node it is in: beside its holder in one look, in a pen with its holder outside after all
//         it can reach. Each as vanilla does it, a search a tick, and as it is done here (ai::nav_move_to_again: what was asked
//         is remembered). Two thousand of them a tick - five hundred players with four each. Millions of asks a second.
#include <array>
#include <cmath>
#include <vector>

#include "ai/control.hpp"
#include "ai/navigation.hpp"
#include "ai/selector.hpp"
#include "bench.hpp"
#include "entity/attributes.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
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
    if (!selected("ai: idle") && !selected("ai: walk") && !selected("ai: led")) return;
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
    {
        // Pens of nine by nine all over the patch, walls of two about them; in each a mob, and who leads it eight blocks off.
        const world::BlockState stone = world::block_info(world::find_block("minecraft:stone")).default_state;
        for (i32 i = 0; i < 80; ++i)
            for (i32 at = 0; at < 80; at += 10)
                for (i32 y = -60; y <= -59; ++y) dim.set_block(at, y, i, stone), dim.set_block(i, y, at, stone);
        dim.update_light();
        dim.end_tick();
        constexpr u32 kLed = 2000;
        for (const bool pen : {false, true}) {
            std::vector<ai::Mind> minds(kLed);
            std::vector<ai::NavAsked> asked(kLed);
            std::vector<ai::Self> selves;
            std::vector<std::array<double, 3>> to;
            ai::NavEnv env{dim, scratch, pool, 1};
            for (u32 i = 0; i < kLed; ++i) {
                ai::nav_init(minds[i].nav, 16.0);
                const double x = 5.5 + 10 * (i % 7), z = 5.5 + 10 * (i / 7 % 7);
                ai::Self self = self_at(x, z);
                const std::array<double, 3> goal{pen ? x + 8.0 : x, -60.0, z};
                for (u32 step = 0; step < 100; ++step) {  // (to where it is to stand)
                    ai::nav_move_to_again(asked[i], minds[i], self, env, goal[0], goal[1], goal[2], 1, 1.0);
                    if (const ai::Path* p = minds[i].nav.path; p && !p->done()) {
                        const ai::PathNode& n = p->nodes()[p->next];  // (node by node: it would not be through with it else)
                        self.x = n.x + 0.5, self.z = n.z + 0.5;
                    }
                    ai::nav_tick(minds[i], self, env);
                }
                selves.push_back(self), to.push_back(goal);
            }
            const auto asks = [&](const char* name, bool remembers) {
                bench(name, kLed, "M asks/s", [&] {
                    u64 went = 0;
                    for (u32 i = 0; i < kLed; ++i)
                        went += remembers ? ai::nav_move_to_again(asked[i], minds[i], selves[i], env, to[i][0], to[i][1],
                                                                  to[i][2], 1, 1.0)
                                          : ai::nav_move_to(minds[i], selves[i], env, to[i][0], to[i][1], to[i][2], 1, 1.0);
                    g_sink = went;
                });
            };
            asks(pen ? "ai: led, in a pen, a search each" : "ai: led, beside its holder, a search each", false);
            asks(pen ? "ai: led, in a pen" : "ai: led, beside its holder", true);
            for (ai::Mind& m : minds) ai::nav_stop(m.nav, pool);
        }
    }
}

}  // namespace benchmark
