// SPDX-License-Identifier: GPL-3.0-or-later
// Entity benchmarks: what a tick of the entity tracker costs at the scale the server is built
// for, and where that cost goes. Every scenario runs the real Store + Tracker against one output
// buffer per player - everything but the sockets.
//
// The scenarios:
//   crowd      500 players inside one another's view, all walking and turning every tick. The
//              worst case: 249 500 (viewer, entity) pairs, every one with news every other tick.
//   spread     the same 500 spread over a 5 km square: a handful of neighbours each. The usual case.
//   mobs       spread players plus 20 000 mobs, a third of them walking. What the design has to
//              survive once mobs exist.
//   steps      500 players within hearing of one another - sixteen blocks - who all walk: the
//              tracker alone, then what each packet and each tick asks of a player's body as well,
//              then with their steps told, each to 499 others. And the same of 500 who stand, who
//              sprint and jump, and who climb stairs: the tracker alone, and all of it.
// For each: milliseconds per tick, bytes per tick, and the same bytes through AES-CFB8, which is what
// the reactors do with them in online mode - the number that says where the time really goes.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <vector>

#include "bench.hpp"
#include "cfb8_batch.hpp"

#include "crypto/cfb8.hpp"
#include "entity/grid.hpp"
#include "entity/store.hpp"
#include "entity/tracker.hpp"
#include "entity/visibility.hpp"
#include "phys/physics.hpp"
#include "proto/entity_codec.hpp"
#include "proto/frame.hpp"
#include "proto/gen/current.hpp"
#include "proto/packets.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"
#include "world/generator.hpp"

namespace benchmark {

namespace {

using entity::Store;
using entity::Tracker;
namespace flag = entity::flag;
namespace et = proto::gen::entity_type;

struct Sim {
    Store store{500};  // as the default max-players: what is not a player has a two-byte id, as in the game
    Tracker tracker{store, 256};
    std::vector<std::unique_ptr<base::ByteBuf>> bufs;
    std::vector<base::ByteBuf*> outs;
    std::vector<crypto::Cfb8> ciphers;
    std::vector<CipherJob> jobs;
    std::vector<double> cx, cz;  // where each entity circles around
    u64 bytes = 0;
    u32 tick_no = 0;

    u32 add(u32 type, bool player, double x, double z, u32 view = 10) {
        Store::Moves mv;
        // (No player leaves a Sim: the next seat is the number seated.)
        const u32 e = tracker.spawn(type, player, Uuid{1, store.size() + 1ull}, x, 64, z, 0, 0, mv,
                                    player ? store.players() : entity::kNone);
        if (mv.n) {  // a mob gave its row to this player
            cx.push_back(cx[mv.m[0].from]);
            cz.push_back(cz[mv.m[0].from]);
            cx[e] = x;
            cz[e] = z;
        } else {
            cx.push_back(x);
            cz.push_back(z);
        }
        if (player) {
            bufs.push_back(std::make_unique<base::ByteBuf>(1 << 16));
            outs.push_back(bufs.back().get());
            tracker.set_view_distance(e, view);
            static const crypto::StreamKey key{{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}, {}};
            ciphers.emplace_back().init(key);
            store.flags[e] |= flag::kOnGround;
        }
        return e;
    }

    // What the packets of one tick do: every player (and every `mob_every`-th mob) takes a step
    // on its circle; players also turn, as a walking client does. Steps come from a table: the
    // benchmark is of the tracker, not of sin().
    static constexpr u32 kSteps = 64;
    double step_x[kSteps], step_z[kSteps];
    float step_yaw[kSteps];
    Sim() {
        for (u32 i = 0; i < kSteps; ++i) {
            const double a = i * (6.283185307179586 / kSteps);
            step_x[i] = std::cos(a) * 2.0;
            step_z[i] = std::sin(a) * 2.0;
            step_yaw[i] = static_cast<float>(i * (360.0 / kSteps) - 180.0);
        }
    }
    void input(u32 mob_every) {
        const u32 np = store.players(), n = store.size();
        for (u32 e = 0; e < np; ++e) {
            const u32 i = (tick_no + e * 7) % kSteps;
            store.x[e] = cx[e] + step_x[i];
            store.z[e] = cz[e] + step_z[i];
            store.yaw[e] = step_yaw[i];
            store.flags[e] |= flag::kMoved;
        }
        if (mob_every)
            for (u32 e = np + tick_no % mob_every; e < n; e += mob_every) {
                const u32 i = (tick_no / mob_every + e * 5) % kSteps;
                store.x[e] = cx[e] + step_x[i] * 4.0;  // a circle of 8 blocks: sections and cells get crossed
                store.z[e] = cz[e] + step_z[i] * 4.0;
            }
    }

    void tick(u32 mob_every, bool encrypt) {
        input(mob_every);
        tracker.tick(outs.data());
        std::copy_n(store.yaw, store.players(), store.head_yaw);
        flush(encrypt);
    }
    void flush(bool encrypt) {
        const u32 np = store.players();
        if (encrypt) {
            jobs.clear();
            for (u32 p = 0; p < np; ++p)
                if (outs[p]->len) jobs.push_back({&ciphers[p], outs[p]->data, outs[p]->len});
            if (!jobs.empty()) encipher_all(jobs);
        }
        for (u32 p = 0; p < np; ++p) {
            bytes += outs[p]->len;
            outs[p]->clear();
        }
        ++tick_no;
    }
};

void scenario(const char* name, Sim& sim, u32 mob_every) {
    const std::string base = std::string("tracker tick, ") + name;
    if (!selected(base.c_str())) return;
    for (int i = 0; i < 40; ++i) sim.tick(mob_every, false);  // everyone paired, buffers at their size
    constexpr int kTicks = 200;
    sim.bytes = 0;
    u32 pairs = 0;
    for (u32 e = 0; e < sim.store.size(); ++e) pairs += sim.tracker.viewers(e);
    const double plain = best_seconds(5, [&] {
        for (int i = 0; i < kTicks; ++i) sim.tick(mob_every, false);
    });
    const double per_tick = static_cast<double>(sim.bytes) / (5.0 * kTicks);
    const double with_aes = best_seconds(3, [&] {
        for (int i = 0; i < kTicks; ++i) sim.tick(mob_every, true);
    });
    report(base.c_str(), plain / kTicks * 1e3, "ms");
    report((base + ": pairs").c_str(), pairs / 1e3, "K");
    report((base + ": sent").c_str(), per_tick / 1024.0, "KiB/tick");
    report((base + ": + AES-CFB8").c_str(), with_aes / kTicks * 1e3, "ms");
}

// A crowd that goes about within hearing of one another: what Game::on_move and Game::tick_player_body ask of a player's body -
// may it be there (phys::too_quick), the move its packet tells of (phys::player_moved), and in its tick the travel that is its
// own (phys::player_tick) - and what comes of that: each one's steps, written once and appended for the 499 others
// (Game::play_player_step, Game::sound_to), who are found by the list of who is near a chunk (Game::players_near). They go about
// the corner of four chunks: a dozen of them and more cross a border in every tick, and the lists are void again each time
// (Game::forget_near). Not here, for there is no Game: the Kind made of a player's state, the effects it is under, and what else
// a border costs.
enum class Goes : u8 {
    kStands,  // its client says so once a second (LocalPlayer.sendPosition), and its body has no velocity but a tick of gravity
    kWalks,   // on the flat, in a circle: its packets take the steps, and its own travel is nothing
    kJumps,   // ...sprinting, off the ground again as soon as it is down: its own travel is a whole one in every tick
    kClimbs,  // to and fro, up four stairs and down four: a tick in three goes up or down by half a block, and falls after it
};
struct Walkers : Sim {
    static constexpr double kGround = -60.0, kAbout = 16.0;
    static constexpr u32 kLeapTicks = 12;  // LivingEntity.travelInAir, from 0.42 up: down with the twelfth
    world::FlatGenerator gen{-64, 24, world::FlatGenerator::default_layers(), 39};
    world::Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    phys::Kind kind = phys::living_kind(0.6f, 1.8f, 0.6f, 0.08);
    struct Walker {
        phys::Body body;
        phys::OwnWay own;
        phys::Movement leg{};
        double from[3] = {0, 0, 0};
        u32 legs = 0;
        i32 chunk[2] = {0, 0};
        bool on_ground = true;
    };
    std::vector<Walker> walkers;
    double leap[kLeapTicks];
    base::ByteBuf sound{256};
    Goes goes = Goes::kWalks;
    u64 steps = 0, lists = 0;
    bool bodies = false, told = false;
    // Game::near_cells_, near_players_, near_made_ - and whether they are void.
    struct NearCell {
        i32 cx = INT32_MIN, cz = 0;
        u64 made = 0;
        u32 first = 0, count = 0;
    };
    std::vector<NearCell> cells = std::vector<NearCell>(1024);
    std::vector<u32> listed;
    u64 made = 0;
    bool stale = true;

    template <class F>
    explicit Walkers(F&& uniform) {
        for (i32 x = -1; x <= 2; ++x)
            for (i32 z = -1; z <= 2; ++z) dim.ticking(x, z);
        kind.player = kind.steps = true;
        // (Circles of two blocks, and ways of six, about places seven apart at the most: nobody is sixteen from anybody.)
        for (u32 i = 0; i < 500; ++i) add(et::kPlayer, true, kAbout + uniform(7), kAbout + uniform(7));
        walkers.resize(store.players());
        double y = 0, vy = 0.42;
        for (double& up : leap) y += vy, up = y, vy = (vy - 0.08) * 0.98;
        leap[kLeapTicks - 1] = 0;
    }

    // Flights along x, over all of z: how high the half of a block at x is.
    static double stair(double x) {
        const i32 half = static_cast<i32>(std::floor(x * 2.0)), k = (half >> 1) & 7;
        return k < 4 ? k + (half & 1 ? 1.0 : 0.5) : (7 - k) + (half & 1 ? 0.5 : 1.0);
    }
    void build_stairs() {
        namespace blk = proto::gen::block;
        const u32 stairs = blk::kStoneStairs, facing = proto::gen::props::stairs::kFacingStride;  // (north, south, west, east)
        for (i32 x = 6; x < 27; ++x)
            for (i32 z = 9; z < 24; ++z) {
                const i32 k = x & 7, up = k < 4 ? k : 7 - k, y = static_cast<i32>(kGround);
                for (i32 i = 0; i < up; ++i) dim.set_block(x, y + i, z, static_cast<world::BlockState>(blk::kStone));
                dim.set_block(x, y + up, z, static_cast<world::BlockState>(stairs + (k < 4 ? 3 : 2) * facing));
            }
    }

    // Where this tick's packet has each of them.
    void clients_move() {
        if (goes == Goes::kWalks || goes == Goes::kJumps) input(0);
        for (u32 e = 0; e < store.players(); ++e) {
            Walker& w = walkers[e];
            w.legs = 1;
            store.y[e] = kGround;
            if (goes == Goes::kStands) {
                store.x[e] = cx[e], store.z[e] = cz[e];
                w.legs = (tick_no + e) % 20 == 0;
            } else if (goes == Goes::kJumps) {
                const u32 i = (tick_no + e * 5) % kLeapTicks;
                store.y[e] = kGround + leap[i];
                w.on_ground = i == kLeapTicks - 1;
            } else if (goes == Goes::kClimbs) {
                const u32 i = (tick_no + e * 7) % 64;
                const double x = cx[e] + (static_cast<double>(i < 32 ? i : 64 - i) - 16.0) * 0.1875;
                store.x[e] = x, store.z[e] = cz[e];
                store.y[e] = kGround + std::max({stair(x - 0.3), stair(x), stair(x + 0.3)});
            }
            if (w.legs) store.flags[e] |= flag::kMoved;
        }
    }
    // Another crowd, each of whom has done nothing yet.
    void begin(Goes how) {
        goes = how;
        kind.sprints = how == Goes::kJumps;
        for (Walker& w : walkers) w = {};
        clients_move();
        for (u32 e = 0; e < store.players(); ++e) {
            Walker& w = walkers[e];
            w.from[0] = store.x[e], w.from[1] = store.y[e], w.from[2] = store.z[e];
            w.chunk[0] = floor_div16(store.x[e]), w.chunk[1] = floor_div16(store.z[e]);
            store.vx[e] = store.vy[e] = store.vz[e] = 0;
        }
    }
    static i32 floor_div16(double v) { return static_cast<i32>(std::floor(v / 16.0)); }

    std::span<const u32> players_near(i32 x, i32 z) {
        if (stale) stale = false, ++made, listed.clear();
        NearCell& c = cells[(static_cast<u32>(x) * 0x9E3779B1u ^ static_cast<u32>(z) * 0x85EBCA6Bu) >> 22 & (cells.size() - 1)];
        if (c.made != made || c.cx != x || c.cz != z) {
            c = {x, z, made, static_cast<u32>(listed.size()), 0};
            for (u32 p = 0; p < store.players(); ++p)
                if (std::max(std::abs(walkers[p].chunk[0] - x), std::abs(walkers[p].chunk[1] - z)) <= 2) listed.push_back(p);
            c.count = static_cast<u32>(listed.size()) - c.first;
            ++lists;
        }
        return {listed.data() + c.first, c.count};
    }

    void step(u32 e) {
        Walker& w = walkers[e];
        const world::BlockInfo& on = world::block_info_of(w.body.step_on);
        w.body.heard = 0;
        ++steps;
        if (!told) return;
        sound.clear();
        const double x = w.own.heard_at[0], y = w.own.heard_at[1], z = w.own.heard_at[2];
        proto::write_packet(sound, 256,
                            proto::cb::Sound{on.step_sound, proto::cb::Sound::kSourcePlayers, x, y, z, on.sound_volume * 0.15f,
                                             on.sound_pitch, steps});
        for (const u32 p : players_near(floor_div16(x), floor_div16(z))) {
            const double dx = x - store.x[p], dy = y - store.y[p], dz = z - store.z[p];
            if (p != e && dx * dx + dy * dy + dz * dz < 16.0 * 16.0) outs[p]->append(sound.data, sound.len);
        }
    }

    // The packets of a tick alone: what one costs the thread that reads it, but for who is told of it - with whether there is
    // anything about who goes up from nothing (Game::floats). Their ticks lie between, out of the count. Seconds.
    double packets() {
        phys::World world{dim, scratch};
        clients_move();
        const auto t0 = Clock::now();
        for (u32 e = 0; e < store.players(); ++e) {
            Walker& w = walkers[e];
            phys::Motion m{{store.x[e], store.y[e], store.z[e]}, {store.vx[e], store.vy[e], store.vz[e]}};
            if (UNLIKELY(phys::too_quick(w.from, m.pos, m.vel, 1, w.own.glides))) continue;
            phys::Checked check;
            const bool stood = w.body.vertical_collision_below;
            const double up = m.pos[1] - w.from[1];
            phys::player_moved(world, kind, m, w.body, w.own, w.from, w.on_ground, store.yaw[e], w.leg, check);
            back += check.put_back;
            if (up >= -0.03125 && !stood) aloft += phys::nothing_around(world, kind, m.pos);
            store.vx[e] = m.vel[0], store.vy[e] = m.vel[1], store.vz[e] = m.vel[2];
            for (u32 a = 0; a < 3; ++a) w.from[a] = m.pos[a];
        }
        const double spent = std::chrono::duration<double>(Clock::now() - t0).count();
        for (u32 e = 0; e < store.players(); ++e) {
            Walker& w = walkers[e];
            phys::Motion m{{store.x[e], store.y[e], store.z[e]}, {store.vx[e], store.vy[e], store.vz[e]}};
            const double known[3] = {0, 0, 0};
            phys::player_tick(world, kind, m, w.body, w.own, &w.leg, 1, known, store.yaw[e], 0.0f);
            store.vx[e] = m.vel[0], store.vy[e] = m.vel[1], store.vz[e] = m.vel[2];
            w.body.heard = 0, w.body.needs_sync = false;
        }
        return spent;
    }
    u64 back = 0;   // (nobody is put back: the crowd goes by the rules)
    u64 aloft = 0;  // (who has nothing about it: read, that it is asked at all)

    void tick(bool encrypt) {
        const u32 np = store.players();
        phys::World world{dim, scratch};
        clients_move();
        stale = true;  // (the lists are a tick's)
        if (bodies) {
            for (u32 e = 0; e < np; ++e) {
                Walker& w = walkers[e];
                if (!w.legs) continue;
                const i32 to[2] = {floor_div16(store.x[e]), floor_div16(store.z[e])};
                if (to[0] != w.chunk[0] || to[1] != w.chunk[1]) w.chunk[0] = to[0], w.chunk[1] = to[1], stale = true;
                phys::Motion m{{store.x[e], store.y[e], store.z[e]}, {store.vx[e], store.vy[e], store.vz[e]}};
                if (UNLIKELY(phys::too_quick(w.from, m.pos, m.vel, 1, w.own.glides))) continue;  // (nobody here is)
                phys::Checked check;
                phys::player_moved(world, kind, m, w.body, w.own, w.from, w.on_ground, store.yaw[e], w.leg, check);
                if (w.body.needs_sync)
                    store.flags[e] |= flag::kNeedsSync, w.body.needs_sync = false;  // (how a jump goes is told)
                store.vx[e] = m.vel[0], store.vy[e] = m.vel[1], store.vz[e] = m.vel[2];
                for (u32 a = 0; a < 3; ++a) w.from[a] = m.pos[a];
                if (w.body.heard) step(e);
            }
        }
        tracker.tick(outs.data());
        std::copy_n(store.yaw, np, store.head_yaw);
        if (bodies) {
            for (u32 e = 0; e < np; ++e) {
                Walker& w = walkers[e];
                phys::Motion m{{store.x[e], store.y[e], store.z[e]}, {store.vx[e], store.vy[e], store.vz[e]}};
                const double known[3] = {w.leg.to[0] - w.leg.from[0], w.leg.to[1] - w.leg.from[1], w.leg.to[2] - w.leg.from[2]};
                phys::player_tick(world, kind, m, w.body, w.own, &w.leg, w.legs, known, store.yaw[e], 0.0f);
                store.vx[e] = m.vel[0], store.vy[e] = m.vel[1], store.vz[e] = m.vel[2];
                if (w.body.heard) step(e);
            }
        }
        flush(encrypt);
    }
};

template <class F>
void step_benchmarks(F&& uniform) {
    const struct {
        const char* name;
        Goes goes;
        bool bodies, told;
    } runs[] = {{"steps: 500 in hearing walk, the tracker", Goes::kWalks, false, false},
                {"steps: ...and their bodies", Goes::kWalks, true, false},
                {"steps: ...and their steps", Goes::kWalks, true, true},
                {"steps: 500 stand, the tracker", Goes::kStands, false, false},
                {"steps: 500 stand, all of it", Goes::kStands, true, true},
                {"steps: 500 sprint and jump, the tracker", Goes::kJumps, false, false},
                {"steps: 500 sprint and jump, all of it", Goes::kJumps, true, true},
                {"steps: 500 climb stairs, the tracker", Goes::kClimbs, false, false},
                {"steps: 500 climb stairs, all of it", Goes::kClimbs, true, true}};
    std::unique_ptr<Walkers> made;
    bool stairs = false;
    for (const auto& run : runs) {
        const std::string base = run.name;
        if (!selected(base.c_str())) continue;
        if (!made) made = std::make_unique<Walkers>(uniform);
        Walkers& crowd = *made;
        if (run.goes == Goes::kClimbs && !stairs) crowd.build_stairs(), stairs = true;  // (the last: on the ground of the others)
        crowd.bodies = run.bodies, crowd.told = run.told;
        crowd.begin(run.goes);
        for (int i = 0; i < 40; ++i) crowd.tick(false);
        constexpr int kTicks = 100, kPlain = 5, kSealed = 3;
        crowd.bytes = crowd.steps = crowd.lists = 0;
        const double plain = best_seconds(kPlain, [&] {
            for (int i = 0; i < kTicks; ++i) crowd.tick(false);
        });
        const auto a_tick = [](u64 all) { return static_cast<double>(all) / (kPlain * kTicks); };
        const double sent = a_tick(crowd.bytes), steps = a_tick(crowd.steps), lists = a_tick(crowd.lists);
        const double with_aes = best_seconds(kSealed, [&] {
            for (int i = 0; i < kTicks; ++i) crowd.tick(true);
        });
        report(base.c_str(), plain / kTicks * 1e3, "ms");
        if (run.bodies) report((base + ": taken").c_str(), steps, "a tick");
        if (run.told) report((base + ": lists of who is near").c_str(), lists, "a tick");
        report((base + ": sent").c_str(), sent / 1024.0, "KiB/tick");
        report((base + ": + AES-CFB8").c_str(), with_aes / kTicks * 1e3, "ms");
    }
    // What a client says of its place, one packet: over the flat, off the ground, up and down stairs.
    constexpr struct {
        const char* name;
        Goes goes;
    } ways[] = {{"physics: a player's packet, walking", Goes::kWalks},
                {"physics: a player's packet, jumping", Goes::kJumps},
                {"physics: a player's packet, on stairs", Goes::kClimbs}};
    for (const auto& way : ways) {
        if (!selected(way.name)) continue;
        if (!made) made = std::make_unique<Walkers>(uniform);
        if (way.goes == Goes::kClimbs && !stairs) made->build_stairs(), stairs = true;
        made->begin(way.goes);
        double best = 1e30;
        for (int run = 0; run < 7; ++run) {
            double spent = 0;
            for (int i = 0; i < 100; ++i) spent += made->packets(), ++made->tick_no;
            best = std::min(best, spent);
        }
        report(way.name, best / (100.0 * made->store.players()) * 1e9, "ns");
        if (made->back != 0) std::printf("!! %s: %llu were put back\n", way.name, static_cast<unsigned long long>(made->back));
        if (made->aloft > made->tick_no * made->store.players()) std::printf("!! more were in the air than there are\n");
        made->back = made->aloft = 0;
    }
}

}  // namespace

// Attributes (entity::Attributes): what it costs to ask one - of an entity that is what its type
// is, and of one with a base and modifiers of its own - to change one, to make the Kind a tick of
// physics takes from an entity's own, and to write what a sprinting player's client is told.
void attribute_benchmarks() {
    namespace attr = entity::attr;
    if (!selected("attributes")) return;
    Store store{64};
    Tracker tracker(store, 256);
    Store::Moves mv;
    constexpr u32 kEntities = 4096;
    std::vector<u32> slots;
    for (u32 i = 0; i < kEntities; ++i)
        slots.push_back(store.slot[tracker.spawn(i < 64 ? et::kPlayer : et::kPig, i < 64, Uuid{7, i}, i, 64, 0, 0, 0, mv,
                                                 i < 64 ? i : entity::kNone)]);
    entity::Attributes& at = store.attrs;
    u32 i = 0;
    double sum = 0;
    bench("attributes: a value, as its type has it", 1, "M/s", [&] {
        i = (i + 1) & (kEntities - 1);
        sum += at.value(slots[i], attr::kGravity);
    });
    // Half of them with a gravity of their own, and four modifiers on it.
    for (u32 k = 64; k < kEntities; k += 2) {
        at.set_base(slots[k], attr::kGravity, 0.02);
        for (const char* id : {"bench:a", "bench:b", "bench:c", "bench:d"})
            at.add_modifier(slots[k], attr::kGravity, entity::make_modifier(id, 0.001, attr::kAddValue), true);
    }
    bench("attributes: a value, its own", 1, "M/s", [&] {
        i = (i + 2) & (kEntities - 1);
        sum += at.value(slots[i | 64], attr::kGravity);
    });
    u32 sets = 0;
    constexpr u32 kOwn = (kEntities - 64) / 2;
    bench("attributes: a base set (four modifiers summed)", 1, "M/s", [&] {
        // (Another base every time round: one that is the base already is not set.)
        at.set_base(slots[64 + 2 * (sets % kOwn)], attr::kGravity, ((sets / kOwn) & 1) ? 0.03 : 0.04);
        ++sets;
    });
    bench("attributes: sprinting on and off", 1, "M/s", [&] {  // LivingEntity.setSprinting, twice
        i = (i + 1) & 63;
        at.remove_modifier(slots[i], attr::kMovementSpeed, attr::kSprinting.id);
        at.add_modifier(slots[i], attr::kMovementSpeed, entity::fixed_modifier(attr::kSprinting), false);
        at.remove_modifier(slots[i], attr::kMovementSpeed, attr::kSprinting.id);
    });
    // What Game::tick_living does for an entity whose attributes are its own, before it ticks.
    bench("attributes: a tick's Kind, of an entity's own", 1, "M/s", [&] {
        i = (i + 2) & (kEntities - 1);
        const u32 slot = slots[i | 64];
        const phys::Kind kind =
            phys::living_kind(et::kPig, {at.value(slot, attr::kGravity), at.value(slot, attr::kStepHeight),
                                         at.value(slot, attr::kFrictionModifier), at.value(slot, attr::kAirDragModifier),
                                         at.value(slot, attr::kBounciness), at.value(slot, attr::kWaterMovementEfficiency),
                                         at.value(slot, attr::kMovementEfficiency), at.value(slot, attr::kBurningTime)});
        sum += kind.gravity;
    });
    bench("attributes: a tick's Kind, of its type", 1, "M/s", [&] { sum += phys::living_kind(et::kPig).gravity; });
    // update_attributes of a player that sprints: its speed with the modifier, framed.
    for (u32 k = 0; k < 64; ++k) at.add_modifier(slots[k], attr::kMovementSpeed, entity::fixed_modifier(attr::kSprinting), false);
    base::ByteBuf out(1 << 16);
    bench("attributes: update_attributes, a sprinting player's", 1, "M/s", [&] {
        i = (i + 1) & 63;
        if (out.len > (1u << 15)) out.clear();
        tracker.write_attributes(i, 1ull << attr::kMovementSpeed, out);
    });
    g_sink = static_cast<u64>(sum) + out.len;
}

// Who has a UUID (Store::find, entity/identity.hpp), among ten thousand: what it costs whoever asks - beside a walk over all
// of them, which is what there was - and what it costs an entity that is made, while nobody asks and while somebody does.
void uuid_benchmarks() {
    constexpr u32 kEntities = 10000;
    Store store{500};
    Store::Moves mv;
    std::mt19937_64 rng(5);
    std::vector<Uuid> ids;
    for (u32 i = 0; i < kEntities; ++i) {
        ids.push_back({rng(), rng()});
        store.create(i % 4 ? et::kItem : et::kZombie, false, ids[i], i, 64, 0, 0, 0, mv);
    }
    u32 i = 0;
    u64 sum = 0;
    const auto come_and_go = [&] { store.destroy(store.create(et::kItem, false, Uuid{rng(), rng()}, 0, 64, 0, 0, 0, mv), mv); };
    bench("entity: made and gone, nobody asks", 1, "M/s", come_and_go);  // (before anybody has: there is no index)
    bench("entity: by its UUID, a walk over all", 1e3, "K/s", [&] {
        i = (i + 7919) % kEntities;
        for (u32 row = 0; row < store.size(); ++row) {
            if (!(store.uuid[row] == ids[i])) continue;
            sum += row;
            break;
        }
    });
    bench("entity: by its UUID", 1, "M/s", [&] {
        i = (i + 7919) % kEntities;
        sum += store.find(ids[i]);
    });
    bench("entity: by a UUID nobody has", 1, "M/s", [&] { sum += store.find(Uuid{rng(), rng()}); });
    bench("entity: made and gone, while somebody asks", 1, "M/s", [&] {
        if ((++i & 255) == 0) sum += store.find(ids[i % kEntities]);
        come_and_go();
    });
    entity::UuidIndex index;
    bench("entity: by its UUID, the index made", 1e3, "K/s", [&] {
        index.make(store.uuid, store.slot, store.size());
        sum += index.buckets();
    });
    g_sink = sum;
}

// What flies, as a blast has to find it (Game::shots_near), and what the cells for it cost: five hundred who throw wind charges
// as fast as they may have 5 350 in the air - 107 ticks of a block and a half, every way, from within forty blocks of one another
// -, and fifty of them burst in a tick, each asking who is within twice its 1.2 blocks. By a walk over all, and by the cells of a
// grid that all of them are kept in as they fly: both with the flight itself in it, which is what the grid is paid for by. And of
// a quiet evening: a hundred, and one.
void shot_benchmarks() {
    using Cells = entity::BasicGrid<3>;
    static constexpr u32 kLife = 107;
    struct Sky {
        std::vector<double> x, y, z, vx, vz, from_x, from_z;
        std::vector<i32> cx, cz;
        std::vector<u32> cell, age;
        Cells grid;
        bool kept;

        Sky(u32 n, bool in_cells) : kept(in_cells) {
            std::mt19937 rng(7);
            const auto uniform = [&](double span) { return static_cast<double>(rng() % 100000) / 100000.0 * span; };
            for (u32 i = 0; i < n; ++i) {
                const double way = uniform(6.283185307179586);
                vx.push_back(std::cos(way) * 1.5), vz.push_back(std::sin(way) * 1.5);
                from_x.push_back(uniform(40)), from_z.push_back(uniform(40));
                age.push_back(i % kLife);
                x.push_back(from_x[i] + vx[i] * age[i]), y.push_back(64 + uniform(3)), z.push_back(from_z[i] + vz[i] * age[i]);
                cx.push_back(cell_of(x[i])), cz.push_back(cell_of(z[i]));
                cell.push_back(kept ? grid.add(cx[i], cz[i], i) : 0);
            }
        }
        static i32 cell_of(double v) { return Cells::cell_of(proto::floor_int(v)); }
        void fly() {
            for (u32 i = 0; i < x.size(); ++i) {
                if (++age[i] == kLife)
                    age[i] = 0, x[i] = from_x[i], z[i] = from_z[i];
                else
                    x[i] += vx[i], z[i] += vz[i];
                if (!kept) continue;
                const i32 gx = cell_of(x[i]), gz = cell_of(z[i]);
                if (gx == cx[i] && gz == cz[i]) continue;
                if (const u32 filler = grid.remove(cx[i], cz[i], cell[i]); filler != ~0u) cell[filler] = cell[i];
                cx[i] = gx, cz[i] = gz;
                cell[i] = grid.add(gx, gz, i);
            }
        }
        u32 near(double bx, double by, double bz) const {
            const world::Aabb area{{std::floor(bx - 3.4), std::floor(by - 3.4), std::floor(bz - 3.4)},
                                   {std::floor(bx + 3.4), std::floor(by + 3.4), std::floor(bz + 3.4)}};
            u32 found = 0;
            const auto look = [&](u32 i) {
                found += world::intersects(world::entity_box(x[i], y[i] - 0.15, z[i], 0.3125f, 0.3125f), area);
            };
            if (kept)
                grid.for_each(cell_of(area.min[0] - 0.5), cell_of(area.min[2] - 0.5), cell_of(area.max[0] + 0.5),
                              cell_of(area.max[2] + 0.5), look);
            else
                for (u32 i = 0; i < x.size(); ++i) look(i);
            return found;
        }
    };
    struct Case {
        const char* name;
        u32 shots, blasts;
        bool cells;
    };
    for (const Case& c :
         {Case{"blast: 5 350 fly, none bursts", 5350, 0, false}, Case{"blast: 5 350 fly in cells, none bursts", 5350, 0, true},
          Case{"blast: 5 350 fly, 50 burst, a walk", 5350, 50, false},
          Case{"blast: 5 350 fly, 50 burst, by cell", 5350, 50, true}, Case{"blast: 100 fly, one bursts, a walk", 100, 1, false},
          Case{"blast: 100 fly, one bursts, by cell", 100, 1, true}}) {
        if (!selected(c.name)) continue;
        Sky sky(c.shots, c.cells);
        u32 at = 0;
        bench(c.name, 1e3, "K ticks/s", [&] {
            sky.fly();
            u64 found = 0;
            for (u32 b = 0; b < c.blasts; ++b) at = (at + 37) % c.shots, found += sky.near(sky.x[at], sky.y[at], sky.z[at]);
            g_sink = found;
        });
    }
}

void entity_benchmarks() {
    attribute_benchmarks();
    uuid_benchmarks();
    shot_benchmarks();
    std::mt19937 rng(4);
    const auto uniform = [&](double span) { return (static_cast<double>(rng() % 100000) / 100000.0 - 0.5) * span; };

    // ---- the visibility kernel alone: one player's row
    for (const u32 n : {512u, 20480u}) {
        const std::string name = "visibility scan, " + std::to_string(n) + " entities";
        if (!selected(name.c_str())) continue;
        Store store;
        Store::Moves mv;
        for (u32 i = 0; i < n; ++i) store.create(et::kPig, false, Uuid{0, i}, uniform(600), 64, uniform(600), 0, 0, mv);
        std::vector<double> range2(store.capacity(), 160.0 * 160.0);
        std::vector<u64> words(store.capacity() / 64);
        u32 at = 0;
        bench(name.c_str(), 1e3, "K scans/s", [&] {
            at = (at + 1) % n;
            entity::visible_words(store.x, store.z, range2.data(), n / 64, store.x[at], store.z[at], 160.0 * 160.0, words.data());
            g_sink = words[at >> 6];
        });
    }

    // ---- a farm: ten thousand items made in a minute, each gone after five hundred others. A slot that has rested is one that
    // nobody has touched for five thousand entities.
    {
        Store store{500};
        Store::Moves mv;
        const auto made = [&] { return store.handle(store.create(et::kItem, false, Uuid{1, 1}, 0, 64, 0, 0, 0, mv)); };
        std::vector<entity::Handle> live(500);
        for (entity::Handle& h : live) h = made();
        usize at = 0;
        bench("store: an item made and one gone", 1, "M/s", [&] {
            at = at + 1 == live.size() ? 0 : at + 1;
            store.clock_ms += 6;
            store.destroy(store.resolve(live[at]), mv);
            live[at] = made();
        });
        g_sink = store.slot_count();
    }

    {
        Sim crowd;
        for (u32 i = 0; i < 500; ++i) crowd.add(et::kPlayer, true, uniform(40), uniform(40));
        scenario("500 players in a crowd", crowd, 0);
    }
    {
        Sim spread;
        for (u32 i = 0; i < 500; ++i) spread.add(et::kPlayer, true, uniform(5000), uniform(5000));
        scenario("500 players spread out", spread, 0);
    }
    {
        Sim mobs;
        for (u32 i = 0; i < 20000; ++i) mobs.add(i % 5 ? et::kZombie : et::kItem, false, uniform(5000), uniform(5000));
        for (u32 i = 0; i < 500; ++i) mobs.add(et::kPlayer, true, uniform(5000), uniform(5000));
        scenario("500 players + 20000 mobs", mobs, 3);
    }
    step_benchmarks(uniform);
}

}  // namespace benchmark
