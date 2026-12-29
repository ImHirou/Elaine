// SPDX-License-Identifier: GPL-3.0-or-later
// The path search against paths a vanilla server found, and the type of a cell against itself.
//
// tests/unit/data/paths.bin is what tools/vanilla/mob_probe.py recorded on a vanilla 26.4 server (`compare.py
// mob_probe -k paths --keep <dir>`, then `mob_probe.py emit`): some sixty fixtures on a plot of a flat world -
// a wall, a fence, water, a drop - each with a mob at one end and something that leads it at the other, and
// the first path the mob's navigation asked for, as the server tells it to an operator who is subscribed to
// `entity_paths`: the nodes with their types, costs and f, the open set as the heap held it, the closed set,
// the targets. A scenario is searched here over the same blocks at the same coordinates and compared node for
// node, float for float - the open set in the heap's order, the closed set as a set (a HashSet there).
//
// The file (little-endian; see `emit` in the probe):
//   "PATHVEC1"
//   u32 scenarios, then per scenario
//     str name, str entity type ("minecraft:cow")
//     f64 x, y, z                                where the mob stood;  u8 on the ground;  u8 in water
//     i32 max fall distance                      Mob.getMaxFallDistance as it was then (a target, the difficulty)
//     u8 it floats                               a FloatGoal had said setCanFloat(true) to its navigation
//     i32 x, y, z                                the target of the search
//     f32 max path length, i32 reach, i32 max visited nodes, f32 its multiplier
//     u32 n, n x (i32 x, y, z, str block)        the cells of the plot that are not a flat world's
//     u8 reached
//     nodes of the path, of the open set, of the closed set: u32 n, n x (i32 x, y, z, f32 walkedDistance,
//                                                f32 costMalus, u8 closed, u8 PathType, f32 f)
//     u32 n, n x (i32 x, y, z)                   the targets
//   str: u16 length, bytes.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <random>
#include <string>
#include <tuple>
#include <vector>

#include "ai/path.hpp"
#include "entity/attributes.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"

#include "states.hpp"

#include PROTO_GEN_ENTITIES_HPP

using namespace world;
namespace blk = proto::gen::block;
namespace entity_type = proto::gen::entity_type;
namespace path = proto::gen::path;

namespace {

constexpr unsigned char kPaths[] = {
#embed "data/paths.bin"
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
struct Scenario {
    std::string name, mob;
    double pos[3];
    bool on_ground, in_water, floats;
    i32 max_fall;
    proto::BlockPos target;
    ai::PathAsk ask;
    std::vector<BlockAtPos> blocks;
    bool reached;
    std::vector<ai::DebugNode> nodes, open, closed;
    std::vector<proto::BlockPos> targets;
};

std::vector<ai::DebugNode> read_nodes(VectorReader& r) {
    std::vector<ai::DebugNode> out(r.get<u32>());
    for (ai::DebugNode& n : out) {
        n.x = r.get<i32>(), n.y = r.get<i32>(), n.z = r.get<i32>();
        n.walked = r.get<float>(), n.malus = r.get<float>();
        n.closed = r.get<u8>() != 0;
        n.type = r.get<u8>();
        n.f = r.get<float>();
    }
    return out;
}

std::vector<Scenario> load_paths() {
    VectorReader r(kPaths, sizeof kPaths);
    if (std::memcmp(kPaths, "PATHVEC1", 8) != 0) std::abort();
    for (int i = 0; i < 8; ++i) r.get<u8>();
    std::vector<Scenario> out(r.get<u32>());
    for (Scenario& sc : out) {
        sc.name = r.str();
        sc.mob = r.str();
        for (double& v : sc.pos) v = r.get<double>();
        sc.on_ground = r.get<u8>() != 0;
        sc.in_water = r.get<u8>() != 0;
        sc.max_fall = r.get<i32>();
        sc.floats = r.get<u8>() != 0;
        sc.target.x = r.get<i32>(), sc.target.y = r.get<i32>(), sc.target.z = r.get<i32>();
        sc.ask.max_length = r.get<float>();
        sc.ask.reach = r.get<i32>();
        sc.ask.max_visited = r.get<i32>();
        sc.ask.visited_multiplier = r.get<float>();
        sc.blocks.resize(r.get<u32>());
        for (BlockAtPos& b : sc.blocks) {
            b.x = r.get<i32>(), b.y = r.get<i32>(), b.z = r.get<i32>();
            b.block = r.str();
        }
        sc.reached = r.get<u8>() != 0;
        sc.nodes = read_nodes(r);
        sc.open = read_nodes(r);
        sc.closed = read_nodes(r);
        sc.targets.resize(r.get<u32>());
        for (proto::BlockPos& t : sc.targets) t.x = r.get<i32>(), t.y = r.get<i32>(), t.z = r.get<i32>();
    }
    if (!r.done()) std::abort();
    return out;
}

// What a flat world has at that height (FlatGenerator::default_layers).
BlockState flat_at(i32 y) { return y == -64 ? blk::kBedrock : y < -61 ? blk::kDirt : y == -61 ? blk::kGrassBlock : kAir; }

// The walker a mob of that type is to a search, as it stands at `pos` in full health: what the game will
// make of an entity (the step height is its supplier's, the maluses its classes').
ai::Walker walker_of(u32 type, const double pos[3], bool on_ground, bool floats, i32 max_fall, bool in_water = false) {
    const entity_type::Info& info = entity_type::kInfo[type];
    ai::Walker w{};
    w.x = pos[0], w.y = pos[1], w.z = pos[2];
    w.box = entity_box(pos[0], pos[1], pos[2], info.width, info.height);
    w.width = info.width, w.height = info.height;
    w.on_ground = on_ground;
    w.in_floatable_fluid = in_water;
    w.can_float = floats;
    w.max_up_step = static_cast<float>(entity::attr::kBase[entity::attr::kSupplierOf[type]][entity::attr::kStepHeight]);
    w.max_fall = max_fall;
    w.malus = proto::gen::mobs::kMalus[proto::gen::mobs::kMalusRow[type]];
    w.stands_on_lava = w.who.lava = type == entity_type::kStrider;  // (canStandOnFluid)
    w.who.somebody = true;
    w.who.bottom = pos[1];
    return w;
}

std::string show(const ai::DebugNode& n) {
    char text[160];
    std::snprintf(text, sizeof text, "(%d, %d, %d) %s malus %.9g walked %.9g f %.9g%s", n.x, n.y, n.z,
                  n.type < path::kTypeCount ? path::kTypeNames[n.type] : "?", static_cast<double>(n.malus),
                  static_cast<double>(n.walked), static_cast<double>(n.f), n.closed ? " closed" : "");
    return text;
}
bool same(const ai::DebugNode& a, const ai::DebugNode& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z && a.type == b.type && a.closed == b.closed &&
           std::bit_cast<u32>(a.malus) == std::bit_cast<u32>(b.malus) &&
           std::bit_cast<u32>(a.walked) == std::bit_cast<u32>(b.walked) && std::bit_cast<u32>(a.f) == std::bit_cast<u32>(b.f);
}
// The first place two lists of nodes differ at, as text; empty: they are the same.
std::string differ(const char* what, const std::vector<ai::DebugNode>& want, const std::vector<ai::DebugNode>& got) {
    for (usize i = 0; i < std::max(want.size(), got.size()); ++i) {
        if (i < want.size() && i < got.size() && same(want[i], got[i])) continue;
        return std::string(what) + " " + std::to_string(i) + " of " + std::to_string(want.size()) + " / " +
               std::to_string(got.size()) + ": vanilla " + (i < want.size() ? show(want[i]) : "none") + ", here " +
               (i < got.size() ? show(got[i]) : "none");
    }
    return {};
}
std::vector<ai::DebugNode> sorted(std::vector<ai::DebugNode> nodes) {
    std::sort(nodes.begin(), nodes.end(),
              [](const ai::DebugNode& a, const ai::DebugNode& b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
    return nodes;
}

}  // namespace

// Node.createHash, by hand: eight bits of y, fifteen of x from bit 8, of z what a shift by 24 leaves of fifteen,
// the sign of x in the highest bit and that of z in bit 15.
static_assert(ai::node_hash(1, 2, 3) == 0x03000102);
static_assert(ai::node_hash(-1, 5, -1) == static_cast<i32>(0xFF7FFF05u));
static_assert(ai::node_hash(-18892, -60, -14769) ==
              static_cast<i32>((static_cast<u32>(-60) & 0xFF) | ((static_cast<u32>(-18892) & 0x7FFF) << 8) |
                               ((static_cast<u32>(-14769) & 0xFF) << 24) | 0x80000000u | 0x8000u));
static_assert(ai::node_hash(7, 3, 9) == ai::node_hash(7, 259, 9));  // 256 apart in height: one node

TEST(Path, FindsWhatAVanillaServerFound) {
    const std::vector<Scenario> scenarios = load_paths();
    ASSERT_GE(scenarios.size(), 60u);
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    // The plot and what a search can reach around it: every scenario is on the same plot.
    const i32 px = static_cast<i32>(std::floor(scenarios[0].pos[0])), pz = static_cast<i32>(std::floor(scenarios[0].pos[2]));
    for (i32 cx = (px - 48) >> 4; cx <= (px + 48) >> 4; ++cx)
        for (i32 cz = (pz - 48) >> 4; cz <= (pz + 48) >> 4; ++cz) dim.ticking(cx, cz);

    ai::PathScratch scratch;
    ai::PathPool pool;
    ai::PathDebug debug;
    usize failed = 0, compared = 0, unreached = 0, ran_out = 0;
    for (const Scenario& sc : scenarios) {
        SCOPED_TRACE(sc.name);
        for (const BlockAtPos& b : sc.blocks) dim.set_block(b.x, b.y, b.z, state_of(b.block));
        dim.update_light();
        dim.end_tick();
        const u32 type = find_entity_type(sc.mob);
        ASSERT_NE(type, kNoId) << sc.mob;
        ai::Walker who = walker_of(type, sc.pos, sc.on_ground, sc.floats, sc.max_fall, sc.in_water);
        // (An axolotl's navigation makes an AmphibiousNodeEvaluator; a frog's a Frog.FrogNodeEvaluator, that prefers the
        // shallows. A flat world's sea is at -63.)
        float swimming[path::kTypeCount];
        if (type == entity_type::kFrog || type == entity_type::kAxolotl) {
            ai::swimming_malus(who.malus, swimming);
            who.malus = swimming;
            who.amphibious = true;
            who.shallow = who.frog = type == entity_type::kFrog;
            who.sea_level = -63;
        }
        ai::Path* found = ai::find_path(dim, who, std::span(&sc.target, 1), sc.ask, scratch, pool, &debug);
        ASSERT_NE(found, nullptr);

        std::string diff;
        if (found->reached != sc.reached) diff = found->reached ? "reached here, not there" : "reached there, not here";
        if (diff.empty()) diff = differ("node", sc.nodes, debug.nodes);
        if (diff.empty()) diff = differ("open", sc.open, debug.open);
        if (diff.empty()) diff = differ("closed", sorted(sc.closed), sorted(debug.closed));
        if (diff.empty() && sc.targets != debug.targets) diff = "the targets";
        if (diff.empty()) {
            // What a navigation keeps of it is the same path.
            if (found->count != sc.nodes.size()) diff = "the path's length";
            for (u32 i = 0; diff.empty() && i < found->count; ++i) {
                const ai::PathNode& n = found->nodes()[i];
                if (n.x != sc.nodes[i].x || n.y != sc.nodes[i].y || n.z != sc.nodes[i].z || n.type != sc.nodes[i].type)
                    diff = "the path's nodes";
            }
            if (!(found->target == sc.target) || found->next != 0) diff = "the path's target";
        }
        compared += sc.nodes.size() + sc.open.size() + sc.closed.size();
        unreached += !sc.reached;
        ran_out += sc.closed.size() + 1 >= static_cast<usize>(sc.ask.max_visited);
        if (!diff.empty()) {
            ++failed;
            ADD_FAILURE() << sc.name << ": " << diff;
        }
        pool.drop(found);
        for (const BlockAtPos& b : sc.blocks) dim.set_block(b.x, b.y, b.z, flat_at(b.y));
        dim.update_light();
        dim.end_tick();
    }
    EXPECT_EQ(failed, 0u) << "of " << scenarios.size();
    // (The recording is of the kind that asks: thousands of nodes, ways that end short, a search that was
    // stopped at the nodes it may look at.)
    EXPECT_GT(compared, 4000u);
    EXPECT_GT(unreached, 8u);
    EXPECT_GE(ran_out, 1u);
}

// The 24 cells around one are not read where their sections hold nothing a path keeps away from: with and
// without that, a cell is the same type - in worlds of whatever a type hangs on, thrown about at random,
// across the edges of chunks and sections, and after such a block is gone again.
TEST(Path, ACellIsTheTypeTheLongWayGives) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    const char* const kinds[] = {
        "minecraft:stone",       "minecraft:cactus",       "minecraft:water",       "minecraft:lava",
        "minecraft:magma_block", "minecraft:fire",         "minecraft:wither_rose", "minecraft:honey_block",
        "minecraft:powder_snow", "minecraft:oak_trapdoor", "minecraft:oak_fence",   "minecraft:sweet_berry_bush",
        "minecraft:oak_door",    "minecraft:rail",         "minecraft:oak_leaves",  "minecraft:pointed_dripstone",
        "minecraft:campfire",    "minecraft:lily_pad",     "minecraft:cocoa",       "minecraft:stone_slab",
        "minecraft:air",         "minecraft:air",
    };
    std::vector<BlockState> states;
    for (const char* name : kinds) states.push_back(state_of(name));
    std::mt19937 rng(2603);
    u64 cells = 0, typed[path::kTypeCount] = {};
    for (u32 round = 0; round < 40; ++round) {
        // A box over the corner of four chunks and the seam of two sections (y = -48), more or less full.
        const i32 x0 = -6, x1 = 6, y0 = -62, y1 = -40, z0 = -6, z1 = 6;
        const u32 fill = 2 + rng() % 30;  // percent
        std::vector<proto::BlockPos> put;
        for (i32 x = x0; x <= x1; ++x)
            for (i32 y = y0; y <= y1; ++y)
                for (i32 z = z0; z <= z1; ++z)
                    if (rng() % 100 < fill && dim.set_block(x, y, z, states[rng() % states.size()])) put.push_back({x, y, z});
        dim.update_light();
        dim.end_tick();
        ai::Cells reader(dim);
        for (u32 pass = 0; pass < 2; ++pass) {
            for (i32 x = x0 - 2; x <= x1 + 2; ++x) {
                for (i32 y = y0 - 3; y <= y1 + 2; ++y) {
                    for (i32 z = z0 - 2; z <= z1 + 2; ++z) {
                        const ai::PathType want = ai::slow::cell_type(dim, x, y, z), got = ai::cell_type(reader, x, y, z);
                        ASSERT_EQ(want, got) << "round " << round << " at " << x << ", " << y << ", " << z;
                        ++cells, ++typed[got];
                    }
                }
            }
            // ...and with all of it taken away again: what a section has held it may hold.
            if (pass == 0) {
                for (const proto::BlockPos& p : put) dim.set_block(p.x, p.y, p.z, flat_at(p.y));
                dim.update_light();
                dim.end_tick();
            }
        }
    }
    // (The worlds were of the kind that asks: every type a cell can be by itself or by its neighbours came up.)
    for (const u32 t :
         {path::kWalkable, path::kOpen, path::kBlocked, path::kDamagingInNeighbor, path::kFireInNeighbor, path::kWaterBorder,
          path::kDamageCautious, path::kOnTopOfPowderSnow, path::kOnTopOfDropDown, path::kSticky})
        EXPECT_GT(typed[t], 0u) << path::kTypeNames[t];
    EXPECT_GT(cells, 100000u);
}

// WalkNodeEvaluator.getStart, of a mob in the air: it starts from what is below it - from the top of the world down, however
// high over it the mob is.
TEST(Path, AMobHighOverTheWorldStartsFromTheGround) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    ai::PathScratch scratch;
    ai::PathPool pool;
    const ai::PathAsk ask{16.0f, 1, 256};
    const proto::BlockPos there[1] = {{7, -60, 0}};
    const auto from = [&](double y) {
        const double pos[3] = {0.5, y, 0.5};
        return ai::find_path(dim, walker_of(entity_type::kCow, pos, false, true, 3), there, ask, scratch, pool);
    };
    ai::Path* const near = from(-55.0);
    ASSERT_NE(near, nullptr);
    EXPECT_TRUE(near->reached);
    EXPECT_EQ(near->nodes()[0].y, -60);
    for (const double y : {319.0, 320.5, 2.0e7}) {
        ai::Path* const far = from(y);
        ASSERT_NE(far, nullptr);
        EXPECT_TRUE(near->same_as(far)) << y;
        pool.drop(far);
    }
    for (u32 round = 0; round < 100; ++round) pool.drop(from(2.0e9));  // (minutes, a cell at a time)
    pool.drop(near);
}

// With more than one target the path leads to the one that is reached; with none reached, to where the mob
// came nearest one. (No vanilla search of several targets is recorded: this is the rule as the jar has it.)
TEST(Path, SeveralTargets) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -3; cx <= 3; ++cx)
        for (i32 cz = -3; cz <= 3; ++cz) dim.ticking(cx, cz);
    const double pos[3] = {0.5, -60.0, 0.5};
    const ai::Walker cow = walker_of(entity_type::kCow, pos, true, true, 3);
    ai::PathScratch scratch;
    ai::PathPool pool;
    const ai::PathAsk ask{16.0f, 1, 256};
    const proto::BlockPos near_and_far[2] = {{12, -60, 0}, {0, -60, 5}};
    ai::Path* p = ai::find_path(dim, cow, near_and_far, ask, scratch, pool);
    ASSERT_NE(p, nullptr);
    EXPECT_TRUE(p->reached);
    EXPECT_EQ(p->target, (proto::BlockPos{0, -60, 5}));
    EXPECT_EQ(p->nodes()[0].x, 0);
    EXPECT_EQ(p->nodes()[p->count - 1].z, 4);  // within one of it
    ai::Path* again = ai::find_path(dim, cow, near_and_far, ask, scratch, pool);
    EXPECT_TRUE(p->same_as(again));
    pool.drop(again);

    // Both out of reach of a search of so many nodes: the node that came nearest either.
    const proto::BlockPos far[2] = {{40, -60, 0}, {0, -60, -60}};
    ai::Path* q = ai::find_path(dim, cow, far, ask, scratch, pool);
    ASSERT_NE(q, nullptr);
    EXPECT_FALSE(q->reached);
    EXPECT_EQ(q->target, (proto::BlockPos{40, -60, 0}));
    EXPECT_GT(q->nodes()[q->count - 1].x, 5);
    EXPECT_FALSE(p->same_as(q));
    pool.drop(p);
    pool.drop(q);

    // Two of four that are reached at once, by ways of as many nodes - from (4, -60, 0) either is two off -: the first of "new
    // HashSet(4)", whose four buckets have the one at -60 (196, in the first) ahead of the one at -61 (195, in the last). In a
    // table of eight, as it was with room for so many (26.3), it was the other way round.
    const proto::BlockPos four[4] = {{5, -61, 0}, {6, -60, 0}, {60, -60, 0}, {-60, -60, 0}};
    ai::Path* both = ai::find_path(dim, cow, four, ai::PathAsk{16.0f, 2, 256}, scratch, pool);
    ASSERT_NE(both, nullptr);
    EXPECT_TRUE(both->reached);
    EXPECT_EQ(both->count, 5u);
    EXPECT_EQ(both->target, (proto::BlockPos{6, -60, 0}));
    pool.drop(both);

    EXPECT_EQ(ai::find_path(dim, cow, {}, ask, scratch, pool), nullptr);  // nothing asked for: no path
}
