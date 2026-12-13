// SPDX-License-Identifier: GPL-3.0-or-later
// Path search benchmarks ('ai: paths'): what one search of a mob's navigation costs, by how far it leads
// and over what ground.
//
// A cow - one cell wide, two tall, the box of most mobs - on a flat world, asked for a path as its
// navigation asks: a follow range of sixteen (256 nodes at most), a reach of one. The number is
// microseconds a search; beside it, how many nodes the search made (every one is a few cells typed, and
// what is typed is most of the cost).
//   open       nothing in the way: the search goes straight there
//   cluttered  a block in every fifth column, some of them two high: steps up, ways round, corners
//   by water   ponds: cells that cost more, and the cells beside them
//   danger     cactus scattered about: every cell near one reads the 24 around it
//   no way     a wall right across: the search runs until it has looked at its 256 nodes
#include <cmath>
#include <random>
#include <string>
#include <vector>

#include "ai/path.hpp"
#include "bench.hpp"
#include "entity/attributes.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/generator.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace benchmark {

namespace {

constexpr i32 kGround = -60;  // the first air block over a default flat world
constexpr i32 kChunks = 6;    // the patch: 6 x 6 chunks

struct Ground {
    world::FlatGenerator gen{-64, 24, world::FlatGenerator::default_layers(), 39};
    world::Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    std::mt19937_64 rng{2603};

    Ground() {
        for (i32 cx = -1; cx <= kChunks; ++cx)
            for (i32 cz = -1; cz <= kChunks; ++cz) dim.ticking(cx, cz);
    }
    static world::BlockState state(const char* name) {
        const u32 block = world::find_block(name);
        if (block == world::kNoId) std::abort();
        return static_cast<world::BlockState>(world::block_info(block).default_state);
    }
    // `percent` of the columns get `what` at height `y` (and above it, one time in three, when `tall`).
    void scatter(const char* what, i32 y, u32 percent, bool tall = false) {
        const world::BlockState s = state(what);
        for (i32 x = 0; x < kChunks * 16; ++x) {
            for (i32 z = 0; z < kChunks * 16; ++z) {
                if (rng() % 100 >= percent) continue;
                dim.set_block(x, y, z, s);
                if (tall && rng() % 3 == 0) dim.set_block(x, y + 1, z, s);
            }
        }
        dim.update_light();
        dim.end_tick();
    }
};

ai::Walker cow_at(double x, double z) {
    namespace entity_type = proto::gen::entity_type;
    const entity_type::Info& info = entity_type::kInfo[entity_type::kCow];
    ai::Walker w{};
    w.x = x, w.y = kGround, w.z = z;
    w.box = world::entity_box(x, kGround, z, info.width, info.height);
    w.width = info.width, w.height = info.height;
    w.can_float = true;
    w.max_up_step =
        static_cast<float>(entity::attr::kBase[entity::attr::kSupplierOf[entity_type::kCow]][entity::attr::kStepHeight]);
    w.max_fall = 3;
    w.malus = proto::gen::mobs::kMalus[proto::gen::mobs::kMalusRow[entity_type::kCow]];
    w.who.somebody = true;
    w.who.bottom = kGround;
    return w;
}

// Searches from places all over the patch to a target `far` blocks off, in a direction of the place's own.
void searches(const std::string& name, Ground& g, i32 far) {
    if (!selected(name.c_str())) return;
    struct Trip {
        ai::Walker who;
        proto::BlockPos to;
    };
    std::vector<Trip> trips;
    std::mt19937_64 rng{777};
    while (trips.size() < 256) {
        const i32 x = 24 + static_cast<i32>(rng() % (kChunks * 16 - 48)), z = 24 + static_cast<i32>(rng() % (kChunks * 16 - 48));
        const double angle = static_cast<double>(rng() % 6283) / 1000.0;
        const i32 tx = x + static_cast<i32>(std::lround(std::cos(angle) * far)),
                  tz = z + static_cast<i32>(std::lround(std::sin(angle) * far));
        // (A mob stands in the open, and is led to somewhere one can stand.)
        if (!world::is_air(g.dim.block(x, kGround, z)) || !world::is_air(g.dim.block(x, kGround + 1, z)) ||
            world::is_air(g.dim.block(x, kGround - 1, z)) || !world::is_air(g.dim.block(tx, kGround, tz)))
            continue;
        trips.push_back({cow_at(x + 0.5, z + 0.5), {tx, kGround, tz}});
    }
    ai::PathScratch scratch;
    ai::PathPool pool;
    const ai::PathAsk ask{16.0f, 1, 256};
    u64 made = 0, reached = 0, steps = 0;
    const double seconds = best_seconds(7, [&] {
        made = reached = steps = 0;
        for (const Trip& t : trips) {
            ai::Path* p = ai::find_path(g.dim, t.who, std::span(&t.to, 1), ask, scratch, pool);
            made += scratch.nodes.size(), reached += p->reached, steps += p->count;
            pool.drop(p);
        }
    });
    g_sink = steps;
    char line[96];
    std::snprintf(line, sizeof line, "us/search (%llu nodes, %llu%% reached)",
                  static_cast<unsigned long long>(made / trips.size()),
                  static_cast<unsigned long long>(reached * 100 / trips.size()));
    report(name.c_str(), seconds / static_cast<double>(trips.size()) * 1e6, line);
}

}  // namespace

void path_benchmarks() {
    if (!selected("ai: paths")) {
        bool any = false;
        for (const char* name : {"ai: paths, open, 6 blocks", "ai: paths, open, 14 blocks", "ai: paths, cluttered, 6 blocks",
                                 "ai: paths, cluttered, 14 blocks", "ai: paths, by water, 14 blocks",
                                 "ai: paths, danger, 14 blocks", "ai: paths, no way"})
            any |= selected(name);
        if (!any) return;
    }
    {
        Ground g;
        searches("ai: paths, open, 6 blocks", g, 6);
        searches("ai: paths, open, 14 blocks", g, 14);
    }
    {
        Ground g;
        g.scatter("minecraft:stone", kGround, 20, true);
        searches("ai: paths, cluttered, 6 blocks", g, 6);
        searches("ai: paths, cluttered, 14 blocks", g, 14);
    }
    {
        Ground g;
        g.scatter("minecraft:water", kGround - 1, 15);
        searches("ai: paths, by water, 14 blocks", g, 14);
    }
    {
        Ground g;
        g.scatter("minecraft:cactus", kGround, 4);
        searches("ai: paths, danger, 14 blocks", g, 14);
    }
    {
        Ground g;
        // Walls of two right across, every twelve blocks: wherever a search begins, there is one in its way.
        const world::BlockState stone = Ground::state("minecraft:stone");
        for (i32 x = 6; x < kChunks * 16; x += 12)
            for (i32 z = -16; z < (kChunks + 1) * 16; ++z)
                g.dim.set_block(x, kGround, z, stone), g.dim.set_block(x, kGround + 1, z, stone);
        g.dim.update_light();
        g.dim.end_tick();
        searches("ai: paths, no way", g, 14);
    }
}

}  // namespace benchmark
