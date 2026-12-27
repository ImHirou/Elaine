// SPDX-License-Identifier: GPL-3.0-or-later
// What a world of structures is made of, out of files (server/packs/read/structures.cpp, pools.cpp, world_rows.cpp).
//
// The oracle here is stricter than a comparison of tables: a row that says what one says that is there is that one, so of the
// jar's own files **nothing new may be made**. What none of them says is asked by packs further down.
#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "numbers.hpp"
#include "oracle.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/feature_rows.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/spawns.hpp"
#include "server/packs/tags.hpp"
#include "world/block.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/locate.hpp"
#include "worldgen/names.hpp"
#include "worldgen/starts.hpp"
#include "worldgen/structure.hpp"
#include "worldgen/template.hpp"

#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_WORLDGEN_FEATURES_HPP
#include PROTO_GEN_WORLDGEN_HPP  // (ahead of the next: its rows name a heightmap of this)

#include PROTO_GEN_WORLDGEN_JIGSAW_HPP
#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP
#include PROTO_GEN_WORLDGEN_TEMPLATES_HPP

namespace {

namespace reg = proto::reg;
namespace packs = server::packs;
namespace wg = proto::gen::worldgen;
namespace st = wg::structure;
namespace jg = wg::jigsaw;
namespace ft = wg::feature;
namespace tpl = wg::tpl;
namespace sp = proto::gen::spawning;

constexpr std::string_view kStructure = "worldgen/structure", kSet = "worldgen/structure_set", kPool = "worldgen/template_pool",
                           kList = "worldgen/processor_list";

std::vector<u64> words(base::BitView of) {
    std::vector<u64> all(of.words, of.words + of.count);
    while (!all.empty() && all.back() == 0) all.pop_back();
    return all;
}

// But for its place among those of its step, which others have a say in.
void same_structure(const st::Structure& made, const st::Structure& jar) {
    EXPECT_EQ(made.type, jar.type) << jar.name;
    EXPECT_EQ(made.step, jar.step) << jar.name;
    EXPECT_EQ(made.adaptation, jar.adaptation) << jar.name;
    EXPECT_EQ(made.ported, jar.ported) << jar.name;
    EXPECT_EQ(made.param, jar.param) << jar.name;
    EXPECT_EQ(words(made.biomes), words(jar.biomes)) << jar.name;
}
void same_set(const st::Set& made, const st::Set& jar) {
    EXPECT_EQ(made.placed, jar.placed) << jar.name;
    EXPECT_EQ(made.spacing, jar.spacing) << jar.name;
    EXPECT_EQ(made.separation, jar.separation) << jar.name;
    EXPECT_EQ(made.spread, jar.spread) << jar.name;
    EXPECT_EQ(made.salt, jar.salt) << jar.name;
    EXPECT_EQ(made.frequency, jar.frequency) << jar.name;
    EXPECT_EQ(made.reduction, jar.reduction) << jar.name;
    EXPECT_EQ(made.exclusion_set, jar.exclusion_set) << jar.name;
    EXPECT_EQ(made.exclusion_chunks, jar.exclusion_chunks) << jar.name;
    EXPECT_TRUE(std::ranges::equal(made.locate, jar.locate)) << jar.name;
    EXPECT_EQ(made.count, jar.count) << jar.name;
    EXPECT_EQ(words(made.preferred), words(jar.preferred)) << jar.name;
    EXPECT_EQ(made.first, jar.first) << jar.name;
    EXPECT_EQ(made.entries, jar.entries) << jar.name;
}

// Of two of the program's rows.
bool does_the_same(const jg::Element& a, const jg::Element& b) {
    if (a.type != b.type || a.rigid != b.rigid || a.liquid != b.liquid || a.children != b.children ||
        a.processor_count != b.processor_count)
        return false;
    if (a.type == jg::ElementType::kList) {
        for (u32 i = 0; i < a.children; ++i)
            if (!does_the_same(jg::jar::kElements[jg::jar::kChildren[a.a + i]], jg::jar::kElements[jg::jar::kChildren[b.a + i]]))
                return false;
        return true;
    }
    for (u32 i = 0; i < a.processor_count; ++i) {
        const ft::Processor &p = ft::jar::kProcessors[a.processors + i], &q = ft::jar::kProcessors[b.processors + i];
        if (p.op != q.op || p.value != q.value || p.set != q.set || p.rule_count != q.rule_count || p.number != q.number)
            return false;
    }
    return a.a == b.a;
}

// What structures and features have in common, put in its place: as read_kinds does behind the last reader.
void put_rows(packs::Once& made) {
    if (made.features) made.features->put(made.rows), made.features.reset();
    if (made.world) made.world->done(), made.world.reset();
}

#define SAME_ROWS(table) \
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(table), std::span(table.data(), table.size()))) << #table

TEST(PackStructuresOracle, OfTheJarsFilesNothingIsNew) {
    oracle::Jar jar;
    packs::Once made;
    packs::read_structures(jar.reading(), made);
    put_rows(made);
    ASSERT_EQ(made.rows.made_for(st::kStructures).size(), std::size(st::jar::kStructures));
    for (u32 i = 0; i < std::size(st::jar::kStructures); ++i) {
        const st::Structure& row = made.rows.made_for(st::kStructures)[i];
        EXPECT_EQ(row.name, st::jar::kStructures[i].name);
        EXPECT_EQ(row.index, st::jar::kStructures[i].index) << row.name;
        same_structure(row, st::jar::kStructures[i]);
    }
    ASSERT_EQ(made.rows.made_for(st::kSets).size(), std::size(st::jar::kSets));
    for (u32 i = 0; i < std::size(st::jar::kSets); ++i) same_set(made.rows.made_for(st::kSets)[i], st::jar::kSets[i]);
    SAME_ROWS(st::kSetOrder);
    SAME_ROWS(st::kStepFirst);
    SAME_ROWS(st::kStepStructures);
    SAME_ROWS(st::kEntries);
    SAME_ROWS(st::kOceanRuins);
    SAME_ROWS(st::kFossilHeights);
    SAME_ROWS(st::kPortals);
    SAME_ROWS(st::kPortalSetups);
    SAME_ROWS(st::kSpawnBoxes);
    SAME_ROWS(sp::kOverrideOf);
    EXPECT_FALSE(made.spawns);  // (nothing comes that comes nowhere else)
    EXPECT_EQ(made.rows.made_for(sp::kOverrides).size(), std::size(sp::jar::kOverrides));
    SAME_ROWS(jg::kPools);
    SAME_ROWS(jg::kElements);
    SAME_ROWS(jg::kChildren);
    SAME_ROWS(jg::kPoolElements);
    SAME_ROWS(jg::kPoolOfName);
    SAME_ROWS(jg::kStructures);
    SAME_ROWS(jg::kAliases);
    SAME_ROWS(jg::kAliasGroups);
    SAME_ROWS(jg::kAliasEntries);
    SAME_ROWS(tpl::kTemplates);
    SAME_ROWS(ft::kProcessors);
    SAME_ROWS(ft::kProcessorRules);
    SAME_ROWS(ft::kPositionTests);
    SAME_ROWS(ft::kRules);
    SAME_ROWS(ft::kRuleLists);
    SAME_ROWS(ft::kInts);
    SAME_ROWS(ft::kHeights);
    SAME_ROWS(ft::kLootTables);
    SAME_ROWS(ft::kStateSets);
}

// The same files under other names, which say what the jar's do: rows of their own, that lead to the same.
TEST(PackStructuresOracle, OfTheSameFilesInAPackTheRowsLeadToTheSame) {
    oracle::Twice twice({kStructure, kSet, kPool, kList});
    packs::Once made;
    packs::read_structures(twice.reading(), made);
    put_rows(made);
    const auto structures = made.rows.made_for(st::kStructures);
    const auto sets = made.rows.made_for(st::kSets);
    constexpr u32 kStructures = std::size(st::jar::kStructures), kSets = std::size(st::jar::kSets);
    ASSERT_EQ(structures.size(), 2 * kStructures);
    ASSERT_EQ(sets.size(), 2 * kSets);
    const auto first = made.rows.made_for(st::kStepFirst), in_step = made.rows.made_for(st::kStepStructures);
    ASSERT_EQ(in_step.size(), structures.size());
    for (u32 i = 0; i < kStructures; ++i) {
        const st::Structure& mine = structures[kStructures + i];
        EXPECT_EQ(mine.name, "x:" + std::string(st::jar::kStructures[i].name.substr(10)));
        same_structure(mine, st::jar::kStructures[i]);
        same_structure(structures[i], st::jar::kStructures[i]);
        EXPECT_EQ(made.rows.made_for(sp::kOverrideOf)[kStructures + i] == sp::kNoOverride,
                  sp::jar::kOverrideOf[i] == sp::kNoOverride);
        // By their names they stand beside one another (Identifier.compareTo: the path, then the namespace), and so does what
        // each draws by.
        EXPECT_EQ(in_step[first[mine.step] + mine.index], kStructures + i);
        EXPECT_EQ(in_step[first[mine.step] + mine.index - 1u], i) << mine.name;
        EXPECT_EQ(mine.index, 2 * st::jar::kStructures[i].index + 1);
    }
    const auto order = made.rows.made_for(st::kSetOrder);
    ASSERT_EQ(order.size(), 2 * kSets);
    for (u32 i = 0; i < kSets; ++i) {
        same_set(sets[kSets + i], st::jar::kSets[i]);
        EXPECT_EQ(order[2 * i], i);
        EXPECT_EQ(order[2 * i + 1], kSets + i);
    }
    const auto pools = made.rows.made_for(jg::kPools);
    const auto drawn = made.rows.made_for(jg::kPoolElements);
    constexpr u32 kPools = std::size(jg::jar::kPools);
    ASSERT_EQ(pools.size(), 2 * kPools);
    std::map<std::string_view, const jg::Pool*> by_name;
    for (const jg::Pool& pool : pools) by_name[pool.name] = &pool;
    for (const jg::Pool& theirs : jg::jar::kPools) {
        const jg::Pool* const mine = by_name["x:" + std::string(theirs.name.substr(10))];
        ASSERT_NE(mine, nullptr) << theirs.name;
        EXPECT_EQ(mine->fallback, theirs.fallback) << theirs.name;
        EXPECT_EQ(mine->max_size, theirs.max_size) << theirs.name;
        ASSERT_EQ(mine->count, theirs.count) << theirs.name;
        for (u32 i = 0; i < mine->count; ++i)
            // (The jar's table has some twice that do the same: they are saved as they are written.)
            EXPECT_TRUE(does_the_same(jg::jar::kElements[drawn[mine->first + i]],
                                      jg::jar::kElements[jg::jar::kPoolElements[theirs.first + i]]))
                << theirs.name << ", " << i;
    }
    SAME_ROWS(jg::kElements);
    SAME_ROWS(jg::kStructures);
    SAME_ROWS(tpl::kTemplates);
    SAME_ROWS(ft::kProcessors);
    SAME_ROWS(ft::kStateSets);
}

// ---- what none of the jar's files says, a pack for each

using pack_numbers::PackNumbers;
using pack_numbers::Strings;

struct PackStructures : PackNumbers {
    std::unique_ptr<Run> registries;
    packs::Once made;
    base::LiveTables tables;
    std::vector<std::string> wrong;

    // A pack of these files, each by its name in `worldgen/`: "structure/a={...}".
    void read(const Strings& files) {
        Strings all;
        for (const std::string& f : files) {
            const usize says = f.find('=');
            all.push_back("x/worldgen/" + f.substr(0, says) + ".json" + f.substr(says));
        }
        put("p", all);
        tables.undo(), registries.reset(), made.rows = {}, made.spawns.reset(), wrong.clear();
        registries = run({"p"});
        // (As the server lays them: of the jar's own files those of the kinds that somebody reads.)
        const packs::Resources laid_over(laid({"p"}).packs(), &packs::lies_there_at_the_start);
        const packs::Numbers numbers;
        packs::Problems problems(laid_over);
        packs::read_structures(packs::Reading{laid_over, numbers, problems, {}}, made);
        put_rows(made);
        if (made.spawns) made.spawns->put(made.rows);
        for (const packs::Problems::Wrong& w : problems.all()) wrong.push_back(w.id + ": " + w.what);
        tables.apply(made.rows.patches());
    }
    static const st::Structure& structure(std::string_view id) {
        for (const st::Structure& s : st::kStructures)
            if (s.name == id) return s;
        ADD_FAILURE() << "no structure " << id;
        return st::kStructures[0];
    }
    static const jg::Structure& jigsaw(std::string_view id) { return jg::kStructures[structure(id).param]; }
    static const jg::Pool& pool(std::string_view id) {
        for (const jg::Pool& p : jg::kPools)
            if (p.name == id) return p;
        ADD_FAILURE() << "no pool " << id;
        return jg::kPools[0];
    }
    static const jg::Element& element(std::string_view of, u32 i = 0) {
        return jg::kElements[jg::kPoolElements[pool(of).first + i]];
    }
    // The processors of the first element of a pool.
    static std::vector<ft::Processor> processors(std::string_view of) {
        const jg::Element& e = element(of);
        return {ft::kProcessors.data() + e.processors, ft::kProcessors.data() + e.processors + e.processor_count};
    }
    static bool in_set(u32 set, u32 state) {
        return ft::kStateSets[usize{set} * ft::kStateSetBytes + (state >> 3)] >> (state & 7) & 1;
    }
};

const std::string kPlaced = R"("placement":{"type":"random_spread","spacing":9,"separation":3,"salt":5})";
std::string pool_of(const std::string& elements, const std::string& fallback = "\"empty\"") {
    return R"({"fallback":)" + fallback + R"(,"elements":[)" + elements + "]}";
}
// An igloo's top, as anything's piece: a template there is, without a jigsaw.
std::string single(const std::string& processors = "\"empty\"", const std::string& more = "", int weight = 1) {
    return R"({"weight":)" + std::to_string(weight) +
           R"(,"element":{"element_type":"single_pool_element","location":"igloo/top",)" +
           R"("projection":"rigid","processors":)" + processors + more + "}}";
}
std::string jigsaw_file(const std::string& more = "", const std::string& pool = "\"x:p\"",
                        const std::string& height = R"({"absolute":3})", const std::string& far = "80") {
    return R"({"type":"jigsaw","biomes":"plains","step":"surface_structures","spawn_overrides":{},"start_pool":)" + pool +
           R"(,"size":3,"start_height":)" + height + R"(,"use_expansion_hack":false,"max_distance_from_center":)" + far + more +
           "}";
}

TEST_F(PackStructures, ProcessorsOfEveryKind) {
    const auto list = [](const std::string& of) { return "[" + of + "]"; };
    // (An IntProvider, a state with its properties, a processor over another than a rule; the list alone, and one in a pool.)
    read({"processor_list/alone=" +
              list(R"({"processor_type":"nop"},{"processor_type":"gravity","heightmap":"OCEAN_FLOOR_WG","offset":-3})"),
          "processor_list/drawn=" +
              list(R"({"processor_type":"capped","limit":{"type":"uniform","min_inclusive":2,"max_inclusive":4},)"
                   R"("delegate":{"processor_type":"block_rot","integrity":0.5}})"),
          "template_pool/p=" + pool_of(single("\"x:alone\"")), "template_pool/q=" + pool_of(single("\"x:drawn\"")),
          "template_pool/r=" + pool_of(single(list(R"({"processor_type":"jigsaw_replacement"},{"processor_type":"block_ignore",)"
                                                   R"("blocks":["stone",{"id":"oak_log","properties":{"axis":"x"}}]})")))});
    EXPECT_EQ(wrong, Strings{});
    const auto alone = processors("x:p");
    ASSERT_EQ(alone.size(), 1u);  // (one that does nothing is none)
    EXPECT_EQ(alone[0].op, ft::ProcessorOp::kGravity);
    EXPECT_EQ(alone[0].set, world::heightmap::kOceanFloorWg);
    EXPECT_EQ(alone[0].number, -3);
    const auto drawn = processors("x:q");
    ASSERT_EQ(drawn.size(), 1u);
    EXPECT_EQ(drawn[0].op, ft::ProcessorOp::kCapped);
    ASSERT_NE(drawn[0].set, 0);
    EXPECT_EQ(ft::kInts[drawn[0].set - 1u].op, ft::IntOp::kUniform);
    EXPECT_EQ(ft::kInts[drawn[0].set - 1u].b, 4);
    EXPECT_EQ(ft::kProcessors[drawn[0].rules].op, ft::ProcessorOp::kBlockRot);
    const auto written = processors("x:r");
    ASSERT_EQ(written.size(), 2u);
    EXPECT_EQ(written[0].op, ft::ProcessorOp::kJigsawReplacement);
    // (A state in block_ignore stands for its block.)
    namespace blk = proto::gen::block;
    EXPECT_TRUE(in_set(written[1].set, blk::kStone));
    for (u32 axis = 0; axis < 3; ++axis)
        EXPECT_TRUE(in_set(written[1].set, world::block_info(world::find_block("minecraft:oak_log")).first_state + axis));
    EXPECT_FALSE(in_set(written[1].set, blk::kDirt));
}

TEST_F(PackStructures, RulesOfEveryKind) {
    const auto rule = [](const std::string& test, const std::string& more = "") {
        return R"({"processor_type":"rule","rules":[{"input_predicate":)" + test +
               R"(,"location_predicate":{"predicate_type":"always_true"},"output_state":"dirt")" + more + "}]}";
    };
    const std::string stone = R"({"predicate_type":"block_match","block":"stone"})";
    const std::string log = R"({"predicate_type":"tag_match","tag":"oak_logs"})";
    const std::string high = R"({"predicate_type":"height_match","min_inclusive":4,"max_inclusive":70})";
    const std::string drawn = R"({"predicate_type":"random_block_match","block":"stone","probability":0.25})";
    const auto lists = [&](const std::string& kind, const std::string& of) {
        return R"({"predicate_type":")" + kind + R"(","rules":[)" + of + "]}";
    };
    const std::string not_stone = R"({"predicate_type":"not","rule":)" + stone + "}";
    const std::string linear = R"(,"position_predicate":{"predicate_type":"linear_pos","max_chance":0.5,"max_dist":9})";
    // (lenientOptionalFieldOf: of one that is wrong nothing is said.)
    const std::string wrong_place = R"(,"position_predicate":{"predicate_type":"linear_pos","max_chance":"high"})";
    const std::vector<std::string> all = {rule(lists("any_of", stone + "," + log)),
                                          rule(not_stone),
                                          rule(lists("all_of", stone + "," + high)),
                                          rule(lists("any_of", drawn + "," + high)),
                                          rule(stone, linear),
                                          rule(stone, wrong_place),
                                          rule(R"({"predicate_type":"tag_match","tag":"x:no_such"})"),
                                          rule(lists("all_of", ""))};
    Strings files;
    for (usize i = 0; i < all.size(); ++i)
        files.push_back("template_pool/p" + std::to_string(i) + "=" + pool_of(single("[" + all[i] + "]")));
    read(files);
    EXPECT_EQ(wrong, Strings{});
    const auto of = [&](u32 i) { return ft::kProcessorRules[processors("x:p" + std::to_string(i)).at(0).rules]; };
    const auto test = [&](u32 i) { return ft::kRules[of(i).input]; };
    namespace blk = proto::gen::block;
    const u32 oak = world::block_info(world::find_block("minecraft:oak_log")).first_state;
    // What is made of sets alone is one.
    ASSERT_EQ(test(0).op, ft::RuleOp::kStateIn);
    EXPECT_TRUE(in_set(static_cast<u32>(test(0).a), blk::kStone) && in_set(static_cast<u32>(test(0).a), oak));
    EXPECT_FALSE(in_set(static_cast<u32>(test(0).a), blk::kDirt));
    ASSERT_EQ(test(1).op, ft::RuleOp::kStateIn);
    EXPECT_TRUE(in_set(static_cast<u32>(test(1).a), 0) && in_set(static_cast<u32>(test(1).a), oak));
    EXPECT_FALSE(in_set(static_cast<u32>(test(1).a), blk::kStone));
    ASSERT_EQ(test(2).op, ft::RuleOp::kAllOf);
    ASSERT_EQ(test(2).b, 2);
    const ft::Rule& height = ft::kRules[ft::kRuleLists[static_cast<u32>(test(2).a) + 1]];
    EXPECT_EQ(height.op, ft::RuleOp::kHeight);
    EXPECT_EQ(height.a, 4);
    EXPECT_EQ(height.b, 70);
    ASSERT_EQ(test(3).op, ft::RuleOp::kAnyOf);
    EXPECT_EQ(ft::kRules[ft::kRuleLists[static_cast<u32>(test(3).a)]].op, ft::RuleOp::kRandomStateIn);
    ASSERT_NE(of(4).position, 0);
    const ft::PositionTest& place = ft::kPositionTests[of(4).position - 1u];
    EXPECT_EQ(place.axis, 3);
    EXPECT_EQ(place.max_chance, 0.5f);
    EXPECT_EQ(place.max_dist, 9);
    EXPECT_EQ(of(5).position, 0);
    ASSERT_EQ(test(6).op, ft::RuleOp::kStateIn);
    EXPECT_FALSE(in_set(static_cast<u32>(test(6).a), 0) || in_set(static_cast<u32>(test(6).a), blk::kStone));
    ASSERT_EQ(test(7).op, ft::RuleOp::kStateIn);  // (all of none hold)
    EXPECT_TRUE(in_set(static_cast<u32>(test(7).a), 0) && in_set(static_cast<u32>(test(7).a), blk::kStone));
}

TEST_F(PackStructures, PoolsWithinPoolsAndListsWithinLists) {
    const std::string empty = R"({"element_type":"empty_pool_element"})";
    const auto list = [](const std::string& of, const std::string& as) {
        return R"({"element_type":"list_pool_element","projection":")" + as + R"(","elements":[)" + of + "]}";
    };
    const std::string top =
        R"({"element_type":"legacy_single_pool_element","location":"igloo/top","projection":"rigid","processors":"empty",)"
        R"("override_liquid_settings":"ignore_waterlogging"})";
    const std::string feature = R"({"element_type":"feature_pool_element","feature":"pile_hay","projection":"rigid"})";
    read({"template_pool/p=" + pool_of(R"({"weight":3,"element":)" + list(list(top, "rigid") + "," + empty, "terrain_matching") +
                                           "}," + R"({"weight":2,"element":)" + feature + "}",
                                       pool_of(single())),
          "structure/s=" + jigsaw_file("", pool_of(single()))});
    EXPECT_EQ(wrong, Strings{});
    EXPECT_EQ(pool("x:p").count, 5u);
    const jg::Element& outer = element("x:p");
    ASSERT_EQ(outer.type, jg::ElementType::kList);
    ASSERT_EQ(outer.children, 2);
    const jg::Element& inner = jg::kElements[jg::kChildren[outer.a]];
    ASSERT_EQ(inner.type, jg::ElementType::kList);
    // ListPoolElement.setProjectionOnEachElement: as the outermost says, all the way down.
    EXPECT_FALSE(outer.rigid || inner.rigid || jg::kElements[jg::kChildren[inner.a]].rigid);
    EXPECT_EQ(jg::kElements[jg::kChildren[inner.a]].liquid, 2);
    EXPECT_EQ(element("x:p", 3).type, jg::ElementType::kFeature);
    EXPECT_EQ(ft::kPlacedNames[element("x:p", 3).a], "minecraft:pile_hay");
    // A pool that is written out has no name, and is a pool.
    const jg::Pool& fallback = jg::kPools[pool("x:p").fallback];
    EXPECT_EQ(fallback.name, "");
    EXPECT_EQ(fallback.count, 1u);
    EXPECT_EQ(jg::kPools[jigsaw("x:s").start_pool].count, 1u);
    EXPECT_TRUE(structure("x:s").ported);
}

TEST_F(PackStructures, WhatAStructureMaySayOfItself) {
    const auto group = [](const std::string& of) {
        return R"({"type":"random_group","groups":[{"weight":1,"data":[)" + of + "]}]}";
    };
    const std::string direct = R"({"type":"direct","alias":"x:a","target":"x:p"})";
    read(
        {"template_pool/p=" + pool_of(single()),
         "structure/wide=" +
             jigsaw_file(R"(,"dimension_padding":{"bottom":4,"top":"none"},"terrain_adaptation":"bury",)"
                         R"("project_start_to_heightmap":"MOTION_BLOCKING","pool_aliases":[)" +
                             group(group(direct)) + "]",
                         "\"x:p\"",
                         R"({"type":"trapezoid","min_inclusive":{"above_bottom":2},"max_inclusive":{"below_top":3},"plateau":5})",
                         R"({"horizontal":116})"),
         "structure/low=" +
             jigsaw_file(
                 "", "\"x:p\"",
                 R"({"type":"weighted_list","distribution":[{"weight":2,"data":{"absolute":7}},)"
                 R"({"weight":3,"data":{"type":"uniform","min_inclusive":{"absolute":1},"max_inclusive":{"absolute":4}}}]})"),
         R"(structure/hut={"type":"swamp_hut","biomes":["swamp","desert"],"step":"strongholds","spawn_overrides":{"creature":)"
         R"({"bounding_box":"full","spawns":[{"type":"cat","weight":70000,"count":{"type":"uniform","min_inclusive":1,"max_inclusive":3}},)"
         R"({"type":"pig","weight":1,"count":{"type":"clamped","source":{"type":"uniform","min_inclusive":1,"max_inclusive":9},)"
         R"("min_inclusive":2,"max_inclusive":4}}]}}})",
         R"(structure/bone={"type":"nether_fossil","biomes":[],"step":"strongholds","spawn_overrides":{},"height":{"relative_to_sea_level":-4}})"});
    EXPECT_EQ(wrong, Strings{});
    const jg::Structure& wide = jigsaw("x:wide");
    EXPECT_EQ(wide.pad_bottom, 4);
    EXPECT_EQ(wide.pad_top, 0);  // (lenientOptionalFieldOf)
    EXPECT_EQ(wide.max_horizontal, 116);
    EXPECT_EQ(wide.max_vertical, 4064);  // DimensionType.Y_SIZE
    EXPECT_EQ(wide.heightmap, wg::kWorldSurfaceWg);
    ASSERT_NE(wide.height, 0);
    const ft::Height& height = ft::kHeights[wide.height - 1u];
    EXPECT_EQ(height.op, ft::HeightOp::kTrapezoid);
    EXPECT_EQ(height.min_anchor, ft::Anchor::kAboveBottom);
    EXPECT_EQ(height.max_anchor, ft::Anchor::kBelowTop);
    EXPECT_EQ(height.inner, 5);
    ASSERT_EQ(wide.alias_count, 1);
    const jg::Alias& outer = jg::kAliases[wide.aliases];
    ASSERT_EQ(outer.kind, jg::AliasKind::kRandomGroup);
    const jg::Alias& inner = jg::kAliasGroups[jg::kAliasEntries[outer.first].a];
    ASSERT_EQ(inner.kind, jg::AliasKind::kRandomGroup);
    EXPECT_EQ(jg::kAliasGroups[jg::kAliasEntries[inner.first].a].kind, jg::AliasKind::kDirect);
    const ft::Height& low = ft::kHeights[jigsaw("x:low").height - 1u];
    ASSERT_EQ(low.op, ft::HeightOp::kWeightedList);
    EXPECT_EQ(low.max, 2);
    EXPECT_EQ(low.inner, 5);
    const st::Structure& hut = structure("x:hut");
    EXPECT_EQ(hut.type, st::Type::kSwampHut);
    EXPECT_TRUE(hut.ported);
    EXPECT_TRUE(hut.biomes.has(proto::reg::worldgen_biome::kDesert) && hut.biomes.has(proto::reg::worldgen_biome::kSwamp));
    EXPECT_FALSE(hut.biomes.has(proto::reg::worldgen_biome::kPlains));
    const u32 n = static_cast<u32>(&hut - st::kStructures.data());
    ASSERT_NE(sp::kOverrideOf[n], sp::kNoOverride);
    const sp::Override& cats = sp::kOverrides[sp::kOverrideOf[n]][sp::kCreature];
    EXPECT_EQ(cats.box, sp::kWholeBox);
    ASSERT_EQ(cats.list.count, 2u);
    EXPECT_EQ(cats.list.total, 70001u);
    EXPECT_EQ(sp::kEntries[cats.list.first].max, 3);
    EXPECT_EQ(sp::kEntries[cats.list.first].count, 0);
    // (A count that no row says by itself is kept beside the rows, as a biome's is.)
    ASSERT_NE(sp::kEntries[cats.list.first + 1].count, 0);
    ASSERT_NE(server::spawn_counts, nullptr);
    EXPECT_EQ((*server::spawn_counts)[sp::kEntries[cats.list.first + 1].count - 1u].kind, packs::IntProvider::kClamped);
    EXPECT_EQ(sp::kOverrides[sp::kOverrideOf[n]][sp::kMonster].box, sp::kNoBox);
    EXPECT_TRUE(st::kSpawnBoxes[n] & st::kSpawnWhole);
    const st::FossilHeight& bone = st::kFossilHeights[structure("x:bone").param];
    ASSERT_NE(bone.height, 0);
    EXPECT_EQ(ft::kHeights[bone.height - 1u].min_anchor, ft::Anchor::kSeaLevel);
}

TEST_F(PackStructures, SetsOfEveryKind) {
    const std::string igloo = R"({"structures":[{"structure":"igloo","weight":2}],)";
    read(
        {"structure_set/origin=" + igloo + R"("placement":{"type":"dimension_origin"}})",
         "structure_set/far=" + igloo +
             R"("placement":{"type":"random_spread","spacing":9,"separation":3,"salt":5,"spread_type":"triangular",)"
             R"("frequency":0.5,"frequency_reduction_method":"legacy_type_1","locate_offset":[1,-2,3],)"
             R"("exclusion_zone":{"other_set":"x:origin","chunk_count":4}}})",
         "structure_set/ring=" + igloo +
             R"("placement":{"type":"concentric_rings","distance":4,"spread":2,"count":7,"salt":0,"preferred_biomes":"#is_ocean"}})"});
    EXPECT_EQ(wrong, Strings{});
    std::map<std::string_view, const st::Set*> all;
    for (const st::Set& s : st::kSets) all[s.name] = &s;
    EXPECT_EQ(all["x:origin"]->placed, st::Placed::kOrigin);
    const st::Set& far = *all["x:far"];
    EXPECT_EQ(far.spread, st::Spread::kTriangular);
    EXPECT_EQ(far.reduction, st::Reduction::kLegacyType1);
    EXPECT_EQ(far.locate[1], -2);
    EXPECT_EQ(st::kSets[static_cast<u32>(far.exclusion_set)].name, "x:origin");
    EXPECT_EQ(all["x:ring"]->placed, st::Placed::kRings);
    EXPECT_TRUE(all["x:ring"]->preferred.has(proto::reg::worldgen_biome::kOcean));
    // "x:far" stands ahead of the jar's by its name, "x:ring" among them.
    std::vector<std::string_view> order;
    for (const u16 set : st::kSetOrder) order.push_back(st::kSets[set].name);
    EXPECT_EQ(order.size(), std::size(st::kSets));
    EXPECT_TRUE(std::ranges::is_sorted(order, {}, [](std::string_view id) { return id.substr(id.find(':') + 1); }));
}

// Through the generator: it is found where its set puts it, and is what its pool has. In a world without structures it is not.
TEST_F(PackStructures, OneOfAPackStartsWhereItsSetSays) {
    read(
        {"template_pool/p=" + pool_of(single()),
         "structure/a=" + jigsaw_file(R"(,"project_start_to_heightmap":"WORLD_SURFACE_WG")"),
         R"(structure_set/a={"structures":[{"structure":"x:a","weight":1}],"placement":{"type":"random_spread","spacing":6,"separation":2,"salt":5}})"});
    ASSERT_EQ(wrong, Strings{});
    const u32 mine = worldgen::find_structure("x:a");
    ASSERT_NE(mine, ~0u);
    const base::Bits all = worldgen::with_those_of_packs(worldgen::ported_structures());
    EXPECT_TRUE(all.has(mine));
    EXPECT_FALSE(worldgen::with_those_of_packs({}).any());
    worldgen::NoiseGenerator generator(20261227, all);
    worldgen::Search search;
    search.wanted.push_back(static_cast<u16>(mine));
    search.max_radius = 100;
    for (u32 steps = 0; !search.done && steps < 1000; ++steps) generator.locate(search);
    ASSERT_TRUE(search.found);
    EXPECT_EQ(search.structure, mine);
    const i32 cx = search.at[0] >> 4, cz = search.at[2] >> 4;
    const std::unique_ptr<world::GenStarts> square(generator.make_starts(cx >> world::kStartsShift, cz >> world::kStartsShift));
    const worldgen::Starts starts(*square);
    const auto start =
        std::ranges::find_if(starts, [&](const worldgen::Start& s) { return s.structure == mine && s.cx == cx && s.cz == cz; });
    ASSERT_NE(start, starts.end());
    ASSERT_EQ(start->pieces, 1);
    const worldgen::Box& box = worldgen::pieces_of(*start, starts.base)->box;
    const worldgen::Pos size = worldgen::template_size(worldgen::find_template("minecraft:igloo/top"));
    EXPECT_EQ(box.y1 - box.y0 + 1, size.y);
    EXPECT_EQ((box.x1 - box.x0 + 1) + (box.z1 - box.z0 + 1), size.x + size.z);  // (turned one of four ways)
}

// A structure that needs what nobody reads yet is there, and never starts: its place is another's seed. The jar's go on.
TEST_F(PackStructures, WhatNeedsMoreThanThereIsDoesNotStart) {
    const std::string clear =
        R"([{"processor_type":"rule","rules":[{"input_predicate":{"predicate_type":"always_true"},)"
        R"("location_predicate":{"predicate_type":"always_true"},"output_state":"dirt","block_entity_modifier":{"type":"clear"}}]}])";
    const std::string feature =
        R"({"weight":1,"element":{"element_type":"feature_pool_element","feature":"x:hay","projection":"rigid"}})";
    read({R"(placed_feature/hay={"feature":{"type":"no_op"},"placement":[]})", "template_pool/p=" + pool_of(single()),
          "template_pool/hay=" + pool_of(feature), "template_pool/behind=" + pool_of(single(), "\"x:hay\""),
          "template_pool/cleared=" + pool_of(single(clear)), "structure/a=" + jigsaw_file(),
          "structure/b=" + jigsaw_file("", "\"x:hay\""), "structure/c=" + jigsaw_file("", "\"x:behind\""),
          "structure/d=" + jigsaw_file("", "\"x:cleared\""),
          "structure/e=" + jigsaw_file(R"(,"pool_aliases":[{"type":"direct","alias":"x:any","target":"x:hay"}])")});
    EXPECT_EQ(wrong, Strings{});
    EXPECT_FALSE(structure("x:d").ported);
    // (A placed feature in a pool, one of a pack's: in the pool, in what is fallen back to, behind an alias.)
    for (const char* id : {"x:a", "x:b", "x:c", "x:e"}) EXPECT_TRUE(structure(id).ported) << id;
    const jg::Element& hay = element("x:hay");
    ASSERT_EQ(hay.type, jg::ElementType::kFeature);
    EXPECT_EQ(ft::kFeatures[ft::kPlaced[hay.a].feature].type, ft::FeatureType::kNoOp);
    for (u32 i = 0; i < std::size(st::jar::kStructures); ++i) EXPECT_TRUE(st::kStructures[i].ported) << st::kStructures[i].name;
}

// A pack that brings one pool and one structure has all of the jar's read beside them, and those name placed features of the jar,
// whose files the server does not lay as long as nobody reads that kind.
TEST_F(PackStructures, TheJarsPoolsAreReadBesideOneOfAPack) {
    read({"template_pool/p=" + pool_of(single()), "structure/a=" + jigsaw_file()});
    EXPECT_EQ(wrong, Strings{});
    u32 features = 0;
    for (u32 i = 0; i < std::size(jg::jar::kPools); ++i) {
        const jg::Pool &its = jg::kPools[i], &jar = jg::jar::kPools[i];
        ASSERT_EQ(its.count, jar.count) << jar.name;
        for (u32 k = 0; k < jar.count; ++k) {
            const jg::Element &e = jg::kElements[jg::kPoolElements[its.first + k]],
                              &of = jg::jar::kElements[jg::jar::kPoolElements[jar.first + k]];
            ASSERT_EQ(e.type, of.type) << jar.name;
            if (e.type != jg::ElementType::kFeature) continue;
            EXPECT_EQ(e.a, of.a) << jar.name;
            ++features;
        }
    }
    EXPECT_GT(features, 50u);
    for (u32 i = 0; i < std::size(st::jar::kStructures); ++i) EXPECT_TRUE(st::kStructures[i].ported) << st::kStructures[i].name;
}

TEST_F(PackStructures, WhatVanillaRefusesIsRefused) {
    const auto refused = [&](const std::string& file, std::string_view says, const Strings& with = {}) {
        Strings all = with;
        all.push_back(file);
        all.push_back("template_pool/p=" + pool_of(single()));
        read(all);
        ASSERT_FALSE(wrong.empty()) << file;
        EXPECT_NE(wrong[0].find(says), std::string::npos) << file << ": " << wrong[0];
    };
    const std::string igloo = R"({"structures":[{"structure":"igloo","weight":1}],)";
    refused("template_pool/q=" + pool_of(single("\"empty\"", "", 151)), "151");
    refused("template_pool/q=" + pool_of(single("\"x:none\"")), "x:none");
    refused("template_pool/q=" +
                pool_of(R"({"weight":1,"element":{"element_type":"list_pool_element","projection":"rigid","elements":[]}})"),
            "Elements are empty");
    refused(
        "template_pool/q=" +
            pool_of(R"({"weight":1,"element":{"element_type":"feature_pool_element","feature":"x:none","projection":"rigid"}})"),
        "x:none");
    refused("template_pool/q=" + pool_of(single(), "\"x:none\""), "x:none");
    refused("processor_list/q=[{\"processor_type\":\"x:mine\"}]", "x:mine");
    refused("structure/q=" + jigsaw_file(R"(,"terrain_adaptation":"bury")", "\"x:p\"", R"({"absolute":0})", "120"),
            "must not exceed 128");
    refused("structure/q=" + jigsaw_file("", "\"x:p\"", R"({"absolute":5000})"), "5000");
    refused("structure/q=" + jigsaw_file("", "\"x:p\"", R"({"absolute":1,"below_top":2})"), "Both alternatives");
    refused("structure/q=" + jigsaw_file(R"(,"pool_aliases":[{"type":"random","alias":"x:a","targets":[]}])"), "non-zero weight");
    refused(R"(structure/q={"type":"igloo","biomes":"plains","step":"surface_structures"})", "spawn_overrides");
    // (One wrong entry, which a biome would go without.)
    refused(R"(structure/q={"type":"igloo","biomes":"plains","step":"surface_structures","spawn_overrides":{"monster":)"
            R"({"bounding_box":"piece","spawns":[{"type":"cow","weight":1,"count":1},{"type":"x:none","weight":1,"count":1}]}}})",
            "x:none");
    refused("structure_set/q=" + igloo + R"("placement":{"type":"random_spread","spacing":3,"separation":3,"salt":5}})",
            "larger than separation");
    refused("structure_set/q=" + igloo + R"("placement":{"type":"random_spread","spacing":9,"separation":3}})", "salt");
    refused(R"(structure_set/q={"structures":[{"structure":"x:none","weight":1}],)" + kPlaced + "}", "x:none");
    // Two that keep away from one another: vanilla goes from the one to the other for ever.
    const auto away = [&](const std::string& other) {
        return igloo +
               R"("placement":{"type":"random_spread","spacing":9,"separation":3,"salt":5,"exclusion_zone":{"other_set":"x:)" +
               other + R"(","chunk_count":4}}})";
    };
    refused("structure_set/q=" + away("r"), "keeps away", {"structure_set/r=" + away("q")});
    // One behind the other, as a pack of the corpus has them, is no mistake; nor are three: a set that is sparse is asked seldom.
    const std::string last = igloo + kPlaced + "}";
    read({"structure_set/q=" + away("r"), "structure_set/r=" + away("s"), "structure_set/s=" + away("t"),
          "structure_set/t=" + last});
    EXPECT_EQ(wrong, Strings{});
    // But where each may be in every chunk they are asked thirty-three times thirty-three each time.
    const auto dense = [&](const std::string& other) {
        return igloo +
               R"("placement":{"type":"random_spread","spacing":1,"separation":0,"salt":5,"exclusion_zone":{"other_set":"x:)" +
               other + R"(","chunk_count":16}}})";
    };
    refused("structure_set/q=" + dense("r"), "more than this server asks",
            {"structure_set/r=" + dense("s"), "structure_set/s=" + last});
}

// What the code of a mineshaft, of a ruin asks of a tag it asks of the one the server started with - though the pack has no file
// of a structure's.
TEST_F(PackStructures, PiecesGoByThePacksTags) {
    namespace biome = proto::reg::worldgen_biome;
    const auto blocked = [](u32 b) { return base::BitView(st::kMineshaftBlocking).has(b); };
    ASSERT_TRUE(blocked(biome::kDeepDark));
    ASSERT_FALSE(blocked(biome::kPlains));
    put("t", {R"(minecraft/tags/worldgen/biome/mineshaft_blocking.json={"replace":true,"values":["plains"]})",
              R"(minecraft/tags/block/ice.json={"values":["dirt"]})"});
    registries = run({"t"});
    const packs::Resources files = laid({"t"});
    const packs::Numbers numbers;
    packs::Problems problems(files);
    const std::shared_ptr<const proto::Tags> tags = packs::read_tags(&files, numbers, nullptr);
    ASSERT_NE(tags, nullptr);
    packs::read_structures(packs::Reading{files, numbers, problems, {}, nullptr, tags.get()}, made);
    EXPECT_TRUE(problems.none());
    tables.apply(made.rows.patches());
    EXPECT_FALSE(blocked(biome::kDeepDark));
    EXPECT_TRUE(blocked(biome::kPlains));
    const auto ice = [](u32 state) { return base::BitView(st::kSetIce).has(state); };
    EXPECT_TRUE(ice(proto::gen::block::kDirt) && ice(proto::gen::block::kIce));
    EXPECT_FALSE(ice(proto::gen::block::kStone));
    EXPECT_TRUE(made.rows.made_for(st::kMoreFrequentDrowned).empty());  // (no other is made anew)
}

}  // namespace
