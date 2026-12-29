// SPDX-License-Identifier: GPL-3.0-or-later
// Steering against walks a vanilla server's mobs took: the ground navigation, the four controls and
// phys::living_move, replayed with no game.
//
// tests/unit/data/walks.bin is what tools/vanilla/mob_probe.py recorded on a vanilla 26.4 server (`compare.py
// mob_probe -k walk --keep <dir>`, then `mob_probe.py emit-walks`): a cow (a pig, a chicken) on a plot of a flat world, a
// fixture in its way - a slab, a block to jump, a fence, ice, honey, a maze - and a player with its food in
// a hand at the other end. A TemptGoal draws nothing, so the walk is a function of the blocks: where the mob
// is, how fast and how turned, after every tick, as `/data get entity` printed it - the doubles bit for bit.
//
// The test plays the mob's tick in vanilla's order (docs/conventions/mob-ai.md, "The tick") with the one
// goal that runs: TemptGoal - on the mob's even ticks it looks at the player, and asks its navigation for
// the way there, or stops it within two and a half blocks. Which ticks are even is the parity of the id,
// which the recording carries.
//
// A camel has no goals: its Brain leads it (FollowTemptation, MoveToTargetSink) and turns its head (LookAtTargetSink), and
// when those begin is drawn. The recording of one begins with a camel that stood - its speed nought - until it had its path
// and looked at the player, and is given its speed.
//
// The file (little-endian; see `emit_walks` in the probe):
//   "WALKVEC1"
//   u32 scenarios, then per scenario
//     str name, str entity type
//     i32 the mob's id
//     f64 x, y, z                                where the player stood
//     u32 n, n x (i32 x, y, z, str block)        the cells of the plot that are not a flat world's
//     u32 n, n x (f64 pos[3], f64 vel[3], f32 yRot, f32 xRot, u8 on the ground, f64 fall distance)
//                                                the mob as it was summoned, then after every tick
//   str: u16 length, bytes.
#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "ai/control.hpp"
#include "ai/navigation.hpp"
#include "entity/attributes.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include "states.hpp"

#include PROTO_GEN_ENTITIES_HPP

using namespace world;
namespace blk = proto::gen::block;
namespace entity_type = proto::gen::entity_type;

namespace {

constexpr unsigned char kWalks[] = {
#embed "data/walks.bin"
};

class VectorReader {
  public:
    VectorReader(const unsigned char* p, usize n) : p_(p), end_(p + n) {}
    template <class T>
    T get() {
        T v;
        if (p_ + sizeof(T) > end_) std::abort();
        std::memcpy(&v, p_, sizeof(T));
        p_ += sizeof(T);
        return v;
    }
    std::string str() {
        const u16 n = get<u16>();
        std::string s(reinterpret_cast<const char*>(p_), n);
        p_ += n;
        return s;
    }
    bool done() const { return p_ == end_; }

  private:
    const unsigned char* p_;
    const unsigned char* end_;
};

struct BlockAtPos {
    i32 x, y, z;
    std::string block;
};
struct State {
    double pos[3], vel[3];
    float yaw, pitch;
    bool on_ground;
    double fall;
};
struct Walk {
    std::string name, mob;
    i32 id;
    double lure[3];
    std::vector<BlockAtPos> blocks;
    std::vector<State> states;
};

std::vector<Walk> load_walks() {
    VectorReader r(kWalks, sizeof kWalks);
    if (std::memcmp(kWalks, "WALKVEC1", 8) != 0) std::abort();
    for (int i = 0; i < 8; ++i) r.get<u8>();
    std::vector<Walk> out(r.get<u32>());
    for (Walk& w : out) {
        w.name = r.str();
        w.mob = r.str();
        w.id = r.get<i32>();
        for (double& v : w.lure) v = r.get<double>();
        w.blocks.resize(r.get<u32>());
        for (BlockAtPos& b : w.blocks) {
            b.x = r.get<i32>(), b.y = r.get<i32>(), b.z = r.get<i32>();
            b.block = r.str();
        }
        w.states.resize(r.get<u32>());
        for (State& s : w.states) {
            for (double& v : s.pos) v = r.get<double>();
            for (double& v : s.vel) v = r.get<double>();
            s.yaw = r.get<float>(), s.pitch = r.get<float>();
            s.on_ground = r.get<u8>() != 0;
            s.fall = r.get<double>();
        }
    }
    if (!r.done()) std::abort();
    return out;
}

BlockState flat_at(i32 y) { return y == -64 ? blk::kBedrock : y < -61 ? blk::kDirt : y == -61 ? blk::kGrassBlock : kAir; }

u64 bits(double v) { return std::bit_cast<u64>(v); }
// The same double - but for the sign of a zero, which a tag does not have (DoubleTag.valueOf).
bool same_double(double here, double recorded) { return bits(here) == bits(recorded) || (here == 0.0 && recorded == 0.0); }
bool same_float(float here, float recorded) {
    return std::bit_cast<u32>(here) == std::bit_cast<u32>(recorded) || (here == 0.0f && recorded == 0.0f);
}

}  // namespace

// The angles of the controls, by hand: Mth.wrapDegrees, Control.rotateTowards, Mth.rotateIfNecessary.
TEST(Steering, TurnsAsMthDoes) {
    EXPECT_EQ(ai::wrap_degrees(190.0f), -170.0f);
    EXPECT_EQ(ai::wrap_degrees(-190.0f), 170.0f);
    EXPECT_EQ(ai::wrap_degrees(180.0f), -180.0f);
    EXPECT_EQ(ai::wrap_degrees(-180.0f), -180.0f);
    EXPECT_EQ(ai::wrap_degrees(725.0f), 5.0f);
    EXPECT_EQ(ai::rotate_towards(10.0f, 50.0f, 15.0f), 25.0f);    // by no more than the most
    EXPECT_EQ(ai::rotate_towards(350.0f, 10.0f, 30.0f), 370.0f);  // the short way round, and not wrapped
    EXPECT_EQ(ai::rotate_towards(10.0f, 350.0f, 30.0f), -10.0f);
    EXPECT_EQ(ai::rotate_if_necessary(100.0f, 0.0f, 75.0f), 75.0f);  // held within the most of the target
    EXPECT_EQ(ai::rotate_if_necessary(-100.0f, 0.0f, 75.0f), -75.0f);
    EXPECT_EQ(ai::rotate_if_necessary(30.0f, 0.0f, 75.0f), 30.0f);
}

// A wish to jump lasts a tick, and a mob that is told to walk to where it stands stops.
TEST(Steering, AJumpIsOneTicksWish) {
    ai::Mind m;
    ai::jump(m);
    ai::jump_control(m);
    EXPECT_TRUE(m.steer.jumping);
    ai::jump_control(m);
    EXPECT_FALSE(m.steer.jumping);
}

TEST(Steering, ReplaysTheWalksAVanillaServerRecorded) {
    const std::vector<Walk> walks = load_walks();
    ASSERT_GE(walks.size(), 20u);
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    const i32 px = static_cast<i32>(std::floor(walks[0].states[0].pos[0])),
              pz = static_cast<i32>(std::floor(walks[0].states[0].pos[2]));
    for (i32 cx = (px - 48) >> 4; cx <= (px + 48) >> 4; ++cx)
        for (i32 cz = (pz - 48) >> 4; cz <= (pz + 48) >> 4; ++cz) dim.ticking(cx, cz);

    phys::Scratch scratch;
    ai::PathScratch path_scratch;
    ai::PathPool pool;
    usize ticks = 0, failed = 0, jumps = 0, turned = 0;
    usize led_walks = 0, led_steps = 0;  // of what a Brain leads: how many, and the ticks in which one of them went on
    usize led_looks = 0;                 // ...and in which it looked at who leads it
    for (const Walk& walk : walks) {
        SCOPED_TRACE(walk.name);
        for (const BlockAtPos& b : walk.blocks) dim.set_block(b.x, b.y, b.z, state_of(b.block));
        dim.update_light();
        dim.end_tick();
        const u32 type = find_entity_type(walk.mob);
        ASSERT_NE(type, kNoId) << walk.mob;
        const entity_type::Info& info = entity_type::kInfo[type];
        const double* base = entity::attr::kBase[entity::attr::kSupplierOf[type]];
        const phys::Kind& kind = phys::living_kind(type);
        phys::World world{dim, scratch};

        phys::Motion m{};
        phys::Body b;
        const State& s0 = walk.states[0];
        for (u32 a = 0; a < 3; ++a) m.pos[a] = s0.pos[a], m.vel[a] = s0.vel[a];
        float yaw = s0.yaw, pitch = s0.pitch, head = s0.yaw;
        ai::Mind mind;
        mind.body_yaw = yaw;  // Entity.load: "setYBodyRot(getYRot())"
        ai::nav_init(mind.nav, base[entity::attr::kFollowRange]);
        mind.nav.can_float = true;  // (a FloatGoal: it has one)
        mind.steer.floats = true;
        bool tempted = false;  // TemptGoal runs
        // The speed its TemptGoal is made with (<Mob>.registerGoals: a cow's 1.25, a pig's 1.2, a chicken's 1.0) - or, of
        // a mob with a Brain, its FollowTemptation, and how near that brings a grown one.
        double speed_modifier = 0.0, close_enough = 0.0;
        const proto::gen::mobs::Mob* led = nullptr;  // (a mob that is led by its Brain)
        {
            namespace mobs = proto::gen::mobs;
            ASSERT_NE(mobs::kMobOf[type], mobs::kNoMob) << walk.mob;
            const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[type]];
            for (u32 r = mob.goals; r < static_cast<u32>(mob.goals) + mob.goal_count && speed_modifier == 0.0; ++r)
                if (mobs::kRows[r].kind == mobs::kGoalTempt) speed_modifier = mobs::kRows[r].speed;
            if (mob.brain != mobs::kNoBrain) {
                const mobs::Brain& brain = mobs::kBrains[mob.brain];
                for (u32 r = brain.rows; r < static_cast<u32>(brain.rows) + brain.row_count; ++r) {
                    if (mobs::kBehaviorRows[r].kind != mobs::kBehaviorFollowTemptation) continue;
                    speed_modifier = static_cast<double>(mobs::kBehaviorRows[r].f[0]);
                    close_enough = static_cast<double>(mobs::kBehaviorRows[r].f[2]);
                }
                led = &mob;
                b.on_ground = s0.on_ground;
                mind.nav.can_walk_over_fences = type == entity_type::kCamel;  // (Camel's constructor)
            }
            ASSERT_NE(speed_modifier, 0.0) << walk.mob;
        }
        const double eye = walk.lure[1] + static_cast<double>(1.62f);  // the player's getEyeY()
        const proto::BlockPos lure_block{static_cast<i32>(std::floor(walk.lure[0])), static_cast<i32>(std::floor(walk.lure[1])),
                                         static_cast<i32>(std::floor(walk.lure[2]))};
        std::string diff;
        char text[512];
        for (u32 t = 1; t < walk.states.size() && diff.empty(); ++t) {
            const double xo = m.pos[0], zo = m.pos[2];
            ASSERT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
            // ---- LivingEntity.aiStep: applyInput, then Mob.serverAiStep
            mind.steer.xxa *= 0.98f, mind.steer.zza *= 0.98f;
            ++mind.no_action_time;
            ai::Self self{};
            self.x = m.pos[0], self.y = m.pos[1], self.z = m.pos[2];
            self.yaw = yaw, self.pitch = pitch, self.head_yaw = head;
            self.width = info.width, self.height = info.height, self.eye_height = info.eye_height;
            self.max_up_step = kind.max_up_step;
            self.follow_range = static_cast<float>(base[entity::attr::kFollowRange]);
            self.movement_speed = base[entity::attr::kMovementSpeed];
            self.on_ground = b.on_ground, self.in_water = b.in_water, self.in_lava = false;
            self.max_fall = 3;
            self.malus = proto::gen::mobs::kMalus[proto::gen::mobs::kMalusRow[type]];
            self.who.somebody = true, self.who.bottom = m.pos[1];
            ai::NavEnv env{dim, path_scratch, pool, static_cast<i64>(t)};
            if (led) {
                self.max_head_x = led->max_head_x, self.max_head_y = led->max_head_y;
                if (t == 1) {
                    // MoveToTargetSink.start, some ticks ago ("createPath(targetPos, 0)"): what its navigation made of the
                    // path while it stood there is made of it in the first few, and is the same from then on.
                    ai::nav_move_to(mind, self, env, walk.lure[0], walk.lure[1], walk.lure[2], 0, speed_modifier);
                    for (u32 i = 0; i < 8; ++i) ai::nav_tick(mind, self, env);
                }
                // Mob.serverAiStep: the navigation, then the brain (customServerAiStep), then the controls. In one tick of the
                // brain ("getRunningBehaviors": by priority) FollowTemptation takes the walk target away within so many blocks,
                // and MoveToTargetSink, which comes behind it, finds none and stops the navigation - which has said where to go
                // in this tick already: the controls take that step yet, and it is the last.
                ai::nav_tick(mind, self, env);
                const double dx = self.x - walk.lure[0], dy = self.y - walk.lure[1], dz = self.z - walk.lure[2];
                if (dx * dx + dy * dy + dz * dz < close_enough * close_enough) ai::nav_stop(mind.nav, pool);
                // LookAtTargetSink, for as long as it sees who leads it (EntityTracker.isVisibleBy) - and that is as its sensor
                // found it at its last turn, whose phase is drawn: behind a wall it is the recording that says when. A head that
                // looks at nothing is level (StandardLookControl.resetXRotOnTick), and what was looked at is for one tick more.
                const auto level = [&](usize at) { return at < walk.states.size() && walk.states[at].pitch == 0.0f; };
                if (!level(t) && !level(t + 1))
                    ai::set_look_at(mind, walk.lure[0], eye, walk.lure[2], static_cast<float>(led->head_rot_speed),
                                    static_cast<float>(led->max_head_x));
                led_looks += !level(t);
            } else if ((static_cast<i32>(t) + walk.id) % 2 == 0 || t <= 1) {
                // GoalSelector.tick with TemptGoal alone: it starts as it sees the player, and ticks from then on.
                tempted = true;
                ai::set_look_at(mind, walk.lure[0], eye, walk.lure[2], static_cast<float>(self.max_head_y + 20),
                                static_cast<float>(self.max_head_x));
                const double dx = self.x - walk.lure[0], dy = self.y - walk.lure[1], dz = self.z - walk.lure[2];
                if (dx * dx + dy * dy + dz * dz < 2.5 * 2.5)
                    ai::nav_stop(mind.nav, pool);
                else
                    ai::nav_move_to_entity(mind, self, env, lure_block, 1, speed_modifier);
            }
            ASSERT_TRUE(tempted || led);
            if (!led) ai::nav_tick(mind, self, env);
            ai::move_control(mind, self, dim);
            ai::look_control(mind, self);
            ai::jump_control(mind);
            jumps += mind.steer.jumping;
            turned += self.yaw != yaw;
            yaw = self.yaw, pitch = self.pitch, head = self.head_yaw;
            // ---- the jump, travel
            phys::living_move(world, kind, m, b, mind.steer, yaw);
            self.x = m.pos[0], self.y = m.pos[1], self.z = m.pos[2];
            ai::body_rotation(mind, self, xo, zo);
            head = self.head_yaw;
            b.needs_sync = b.sync_position = false;
            b.hurts = 0, b.landed = false;

            const State& want = walk.states[t];
            ++ticks;
            led_steps += led && (m.pos[0] != xo || m.pos[2] != zo);
            for (u32 a = 0; a < 3 && diff.empty(); ++a) {
                if (!same_double(m.pos[a], want.pos[a])) {
                    std::snprintf(text, sizeof text, "tick %u: pos[%u] is %.17g, vanilla %.17g", t, a, m.pos[a], want.pos[a]);
                    diff = text;
                } else if (!same_double(m.vel[a], want.vel[a])) {
                    std::snprintf(text, sizeof text, "tick %u: vel[%u] is %.17g, vanilla %.17g", t, a, m.vel[a], want.vel[a]);
                    diff = text;
                }
            }
            if (diff.empty() && (!same_float(yaw, want.yaw) || !same_float(pitch, want.pitch))) {
                std::snprintf(text, sizeof text, "tick %u: turned (%.9g, %.9g), vanilla (%.9g, %.9g)", t,
                              static_cast<double>(yaw), static_cast<double>(pitch), static_cast<double>(want.yaw),
                              static_cast<double>(want.pitch));
                diff = text;
            }
            if (diff.empty() && b.on_ground != want.on_ground) diff = "tick " + std::to_string(t) + ": on the ground, or not";
            if (diff.empty() && !same_double(b.fall_distance, want.fall))
                diff = "tick " + std::to_string(t) + ": the fall distance";
        }
        if (!diff.empty()) {
            ++failed;
            ADD_FAILURE() << walk.name << ": " << diff;
        }
        if (led) {  // (it came to where FollowTemptation lets it go: a recording of one that held still replays as well)
            ++led_walks;
            const State& last = walk.states.back();
            EXPECT_LT(std::hypot(last.pos[0] - walk.lure[0], last.pos[2] - walk.lure[2]), close_enough);
            EXPECT_GT(std::hypot(last.pos[0] - s0.pos[0], last.pos[2] - s0.pos[2]), 3.0);
        }
        ai::nav_stop(mind.nav, pool);
        for (const BlockAtPos& b2 : walk.blocks) dim.set_block(b2.x, b2.y, b2.z, flat_at(b2.y));
        dim.update_light();
        dim.end_tick();
    }
    EXPECT_EQ(failed, 0u);
    // The recording is of walks: mobs that turn, jump and arrive.
    EXPECT_GT(ticks, 1500u);
    EXPECT_GE(jumps, 5u);
    EXPECT_GT(turned, 30u);
    // ...and of what a Brain leads: six walks of a camel, each of fifty steps or more (nine blocks less three and a half, at a
    // ninth of one a tick), its head at who leads it for most of them.
    EXPECT_GE(led_walks, 6u);
    EXPECT_GE(led_steps, 45 * led_walks);
    EXPECT_GE(led_looks, 40 * led_walks);
}
