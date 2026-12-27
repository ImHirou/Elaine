// SPDX-License-Identifier: GPL-3.0-or-later
// What of a panda asks no game: its genes - what a draw makes, what two of them come to, what a young one has of its parents -,
// what it leaves when it sneezes, and what its rows say - each beside what the 26.3 jar says (Panda, Panda.Gene), written out
// here by hand. What it does is the scenarios' (tests/integration/scenarios/panda.py).
#include <gtest/gtest.h>

#include <map>
#include <set>
#include <vector>

#include "../members.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/goals.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_MOBS_HPP

namespace {

namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
namespace panda = server::panda;

const mobs::Mob& type() { return mobs::kMobs[mobs::kMobOf[entity_type::kPanda]]; }

// nextInt(n) and nextBoolean() (n == 2), as they are asked for: (n, what it answers)
struct Script {
    std::vector<std::pair<u32, u32>> draws;
    usize at = 0;
    u32 operator()(u32 n) {
        EXPECT_LT(at, draws.size()) << "a draw nobody expected, below " << n;
        if (at >= draws.size()) return 0;
        EXPECT_EQ(draws[at].first, n) << "draw " << at;
        return draws[at++].second;
    }
};
panda::Genes child(panda::Genes a, panda::Genes b, std::vector<std::pair<u32, u32>> draws) {
    Script s{std::move(draws)};
    const panda::Genes young = panda::child_of(a, b, s);
    EXPECT_EQ(s.at, s.draws.size()) << "draws that were not made";
    return young;
}

}  // namespace

TEST(Panda, WhatADrawMakesOfAGene) {
    std::map<u32, u32> of_sixteen;
    for (u32 n = 0; n < 16; ++n) ++of_sixteen[panda::gene_of(n)];
    // nextInt(16): 0, 1, 2, 4 one each; 3 and 5 to 8 weak; 9 and 10 brown; five normal
    EXPECT_EQ(of_sixteen, (std::map<u32, u32>{{panda::kNormal, 5},
                                              {panda::kLazy, 1},
                                              {panda::kWorried, 1},
                                              {panda::kPlayful, 1},
                                              {panda::kBrown, 2},
                                              {panda::kWeak, 5},
                                              {panda::kAggressive, 1}}));
    EXPECT_EQ(panda::gene_of(3), panda::kWeak);
    EXPECT_EQ(panda::gene_of(4), panda::kAggressive);
}

TEST(Panda, ARecessiveGeneShowsWhereBothAreIt) {
    for (u32 main = 0; main < panda::kGenes; ++main)
        for (u32 hidden = 0; hidden < panda::kGenes; ++hidden) {
            const bool hides = (main == panda::kBrown || main == panda::kWeak) && hidden != main;
            EXPECT_EQ(panda::variant_of(main, hidden), hides ? panda::kNormal : main) << main << ", " << hidden;
        }
}

TEST(Panda, AYoungOneHasAGeneOfEach) {
    const panda::Genes a{panda::kLazy, panda::kBrown}, b{panda::kPlayful, panda::kWeak};
    // "if (nextBoolean()) { setMainGene(parent1.getOneOfGenesRandomly()); setHiddenGene(parent2...) } else { the other way round
    // }"; "if (nextInt(32) == 0) setMainGene(Gene.getRandom(random))", and the hidden one likewise.
    panda::Genes young = child(a, b, {{2, 1}, {2, 1}, {2, 0}, {32, 1}, {32, 31}});
    EXPECT_EQ(young.main, panda::kLazy);
    EXPECT_EQ(young.hidden, panda::kWeak);
    young = child(a, b, {{2, 0}, {2, 1}, {2, 0}, {32, 5}, {32, 5}});
    EXPECT_EQ(young.main, panda::kPlayful);
    EXPECT_EQ(young.hidden, panda::kBrown);
    young = child(a, b, {{2, 1}, {2, 0}, {2, 1}, {32, 0}, {16, 4}, {32, 0}, {16, 1}});
    EXPECT_EQ(young.main, panda::kAggressive);
    EXPECT_EQ(young.hidden, panda::kWorried);
}

TEST(Panda, OneSneezeInSevenHundredLeavesABallOfSlime) {
    namespace loot = server::loot;
    const auto gives = [](u32 drawn) {
        struct Draw {
            u32 drawn;
            u32 asked = 0;
        } draw{drawn};
        const item::ItemStack none;
        loot::Who who;
        who.type = entity_type::kPanda;
        who.living = true;
        loot::Context ctx{world::kAir,
                          &none,
                          true,
                          &draw,
                          [](void*, i32) { return world::BlockState{world::kAir}; },
                          [](void*) { return 0.0f; },
                          [](void* user, u32 bound) {
                              Draw& d = *static_cast<Draw*>(user);
                              EXPECT_EQ(bound, 700u);  // one, and nothing that weighs 699
                              ++d.asked;
                              return d.drawn;
                          }};
        ctx.who[0] = &who;
        loot::Drop out[loot::kMaxDrops];
        const u32 n = loot::table_loot(ctx, proto::gen::loot::kPandaSneeze, out);
        EXPECT_EQ(draw.asked, 1u);
        return n == 1 ? out[0].item : 0u;
    };
    EXPECT_EQ(gives(0), proto::gen::item::kSlimeBall);
    EXPECT_EQ(gives(1), 0u);
    EXPECT_EQ(gives(699), 0u);
}

TEST(Panda, WhatItsClassSaysOfIt) {
    EXPECT_EQ(type().goal_count, 15u);
    EXPECT_EQ(type().target_count, 1u);
    EXPECT_EQ(mobs::kRows[type().targets].kind, mobs::kGoalPandaHurtByTarget);
    EXPECT_TRUE(server::is_food(type(), proto::gen::item::kBamboo));
    EXPECT_EQ(members_of(type().food).size(), 1u);
    // "EntityTypes.PANDA.getDimensions().scale(0.5f).withEyeHeight(0.28125f)", of 1.3 by 1.25
    EXPECT_EQ(type().baby[0], 1.3f * 0.5f);
    EXPECT_EQ(type().baby[1], 1.25f * 0.5f);
    EXPECT_EQ(type().baby[2], 0.28125f);
    const std::vector<u32> eats = members_of(mobs::panda::kEatsFromGround);
    EXPECT_EQ(std::set<u32>(eats.begin(), eats.end()), (std::set<u32>{proto::gen::item::kBamboo, proto::gen::item::kCake}));
    for (u32 i = 0; i < type().goal_count; ++i) {
        const mobs::GoalRow& row = mobs::kRows[type().goals + i];
        EXPECT_EQ((row.bits & mobs::kRowKept) != 0, row.kind == mobs::kGoalPandaRoll) << i;  // isInterruptable: "return false"
        if (row.kind == mobs::kGoalPandaPanic) {
            EXPECT_EQ(row.f[1], 1.0f);  // PANIC_ENVIRONMENTAL_CAUSES: a blow is none
        }
    }
}
