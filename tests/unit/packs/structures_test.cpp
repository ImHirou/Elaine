// SPDX-License-Identifier: GPL-3.0-or-later
// What a world of structures is made of, out of files (server/packs/read/structures.cpp, pools.cpp, world_rows.cpp).
//
// The oracle here is stricter than a comparison of tables: a row that says what one says that is there is that one, so of the
// jar's own files **nothing new may be made**. What none of them says is asked by packs further down.
#include <gtest/gtest.h>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../void_region.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "server/items/predicates.hpp"
#include "server/loaded_template.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/feature_rows.hpp"
#include "server/packs/read/generation.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/spawns.hpp"
#include "server/packs/read/template_rows.hpp"
#include "server/packs/tags.hpp"
#include "server/templates.hpp"
#include "world/block.hpp"
#include "world/gen_chunk.hpp"
#include "world/region.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/locate.hpp"
#include "worldgen/names.hpp"
#include "worldgen/place.hpp"
#include "worldgen/starts.hpp"
#include "worldgen/structure.hpp"
#include "worldgen/template.hpp"
#include "worldgen/template_view.hpp"
#include "worldgen/terrain.hpp"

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
    if (made.generators) made.generators->put(made.rows), made.generators.reset();
    if (made.features) made.features->put(made.rows), made.features.reset();
    if (made.world) made.world->done(), made.world.reset();
    if (made.spawns) made.spawns->put(made.rows);
    if (made.templates) made.templates->put(made);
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
    EXPECT_TRUE(made.rows.made_for(tpl::kTemplates).empty());  // (nobody has another)
    EXPECT_EQ(made.made_of, "");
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
    EXPECT_TRUE(made.rows.made_for(tpl::kTemplates).empty());  // (nobody has another)
    EXPECT_EQ(made.made_of, "");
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
    void read(const Strings& files, const Strings& besides = {}) {
        Strings all = besides;
        for (const std::string& f : files) {
            const usize says = f.find('=');
            all.push_back("x/worldgen/" + f.substr(0, says) + ".json" + f.substr(says));
        }
        put("p", all);
        tables.undo(), registries.reset(), made.rows = {}, made.spawns.reset(), made.templates.reset(), made.made_of.clear(),
                                           wrong.clear();
        registries = run({"p"});
        // (As the server lays them: of the jar's own files those of the kinds that somebody reads.)
        const packs::Resources laid_over(laid({"p"}).packs(), &packs::lies_there_at_the_start);
        const packs::Numbers numbers;
        packs::Problems problems(laid_over);
        const packs::Compilation lines;
        const packs::Reading reading{laid_over, numbers, problems, lines};
        packs::read_structures(reading, made);
        packs::read_generation(reading, made);  // (for the functions that a pool asks)
        put_rows(made);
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

// What a rule does to what a block carries (RuleBlockEntityModifier), and what the block entity reads then.
TEST_F(PackStructures, RulesChangeWhatABlockCarries) {
    namespace blk = proto::gen::block;
    const auto rule = [](const std::string& in, const std::string& out, const std::string& gives) {
        return R"({"input_predicate":{"predicate_type":"block_match","block":")" + in +
               R"("},"location_predicate":{"predicate_type":"always_true"},"output_state":")" + out +
               R"(","block_entity_modifier":)" + gives + "}";
    };
    const auto rules = [](const std::string& of) { return R"({"processor_type":"rule","rules":[)" + of + "]}"; };
    const auto capped = [](const std::string& of) { return R"({"processor_type":"capped","limit":1,"delegate":)" + of + "}"; };
    const std::string adds = R"({"type":"append_static","data":{"note":{"a":1},"id":"x:y","x":7}})";
    read({"template_pool/clear=" + pool_of(single("[" + rules(rule("barrel", "barrel", R"({"type":"clear"})")) + "]")),
          "template_pool/adds=" + pool_of(single("[" + rules(rule("barrel", "barrel", adds)) + "]")),
          "template_pool/makes=" +
              pool_of(single(
                  "[" +
                  rules(
                      rule("stone", "barrel",
                           R"({"type":"append_static","data":{"LootTable":"minecraft:chests/igloo_chest","LootTableSeed":7}})") +
                      "," +
                      rule("dirt", "suspicious_sand",
                           R"({"type":"append_static","data":{"LootTable":"minecraft:chests/igloo_chest","LootTableSeed":7}})")) +
                  "]")),
          "template_pool/loot=" +
              pool_of(single(
                  "[" +
                  rules(rule("barrel", "barrel", R"({"type":"append_loot","loot_table":"minecraft:chests/simple_dungeon"})") +
                        "," +
                        rule("stone", "suspicious_sand",
                             R"({"type":"append_loot","loot_table":"minecraft:chests/simple_dungeon"})")) +
                  "]")),
          "template_pool/capped=" + pool_of(single("[" + capped(rules(rule("barrel", "barrel", adds))) + "]"))});
    ASSERT_EQ(wrong, Strings{});

    // Barrels that carry something, or nothing, in a row.
    const auto row_of = [](std::vector<std::pair<u16, const char*>> blocks) {
        worldgen::LooseTemplate t;
        t.size = {static_cast<i32>(blocks.size()), 1, 1};
        t.palettes.emplace_back();
        for (const auto& [state, snbt] : blocks) {
            i32 tag = -1;
            if (snbt) {
                base::ByteBuf bytes;
                nbt::SnbtError unread;
                EXPECT_TRUE(nbt::read_snbt_fully(snbt, bytes, unread)) << snbt;
                tag = static_cast<i32>(t.tags.size());
                t.tags.push_back({bytes.data, bytes.data + bytes.len});
            }
            t.palettes[0].push_back({{static_cast<i32>(t.palettes[0].size()), 0, 0}, state, tag});
        }
        std::string why;
        auto its = server::load_template(t, why);
        EXPECT_TRUE(its) << why;
        return its;
    };
    const worldgen::NoiseWorld world(20261227);
    const auto placed = [&](const worldgen::LoadedTemplate& t, std::string_view with) {
        VoidRegion place(world);
        worldgen::FeatureWork work;
        worldgen::TemplateSettings s;
        for (const ft::Processor& p : processors(with)) s.add(p);
        worldgen::FeatureRandom random{worldgen::XoroshiroRandom{u64{1}, u64{2}}};
        EXPECT_TRUE(worldgen::TemplatePlacer(*place.region, work).place(t.view, {0, 0, 0}, s, random, 2));
        std::vector<std::string> tags;
        for (i32 x = 0; x < t.view.size.x; ++x) tags.push_back(place.tag(x, 0, 0));
        tags.push_back(std::to_string(random.next_long()));  // (how much was drawn)
        return tags;
    };
    // The numbers that the source has for the seeds of what draws one.
    worldgen::FeatureRandom source{worldgen::XoroshiroRandom{u64{1}, u64{2}}};
    std::string drawn[4];
    for (std::string& d : drawn) d = std::to_string(source.next_long());
    // ...and AppendLoot's own: the rule's, made of the block's place.
    const auto own = [](i32 x) {
        worldgen::LegacyRandom random(worldgen::position_seed(x, 0, 0));
        return std::to_string(random.next_long());
    };
    const auto at = [](i32 x) { return "x:" + std::to_string(x) + ",y:0,z:0}"; };
    const std::string barrel = "id:\"minecraft:barrel\",", sand = "id:\"minecraft:brushable_block\",";

    const auto three = row_of({{blk::kBarrel, R"({LootTable:"minecraft:chests/igloo_chest",LootTableSeed:5L,note:{b:2}})"},
                               {blk::kBarrel, "{}"},
                               {blk::kBarrel, nullptr}});
    // Clear: what it had is gone; it draws a seed all the same - each that carries a tag, and it has one now -, and names no
    // table.
    EXPECT_EQ(placed(*three, "x:clear"), (Strings{"{components:{}," + barrel + at(0), "{components:{}," + barrel + at(1),
                                                  "{components:{}," + barrel + at(2), drawn[3]}));
    // AppendStatic: into what is there, compound within compound; what a block entity says of itself is not the rule's to say.
    EXPECT_EQ(placed(*three, "x:adds"), (Strings{"{LootTable:\"minecraft:chests/igloo_chest\",LootTableSeed:" + drawn[0] +
                                                     "L,components:{}," + barrel + "note:{a:1b,b:2}," + at(0),
                                                 "{components:{}," + barrel + "note:{a:1b}," + at(1),
                                                 "{components:{}," + barrel + "note:{a:1b}," + at(2), drawn[3]}));
    // ...into a block that carried nothing. A container is given a seed as it is placed, whatever the rule says; sand keeps its.
    // (A whole number of a JSON file is as small a tag as holds it: JsonOps.)
    const auto plain = row_of({{blk::kStone, nullptr}, {blk::kDirt, nullptr}});
    EXPECT_EQ(
        placed(*plain, "x:makes"),
        (Strings{"{LootTable:\"minecraft:chests/igloo_chest\",LootTableSeed:" + drawn[0] + "L,components:{}," + barrel + at(0),
                 "{LootTable:\"minecraft:chests/igloo_chest\",LootTableSeed:7b,components:{}," + sand + at(1), drawn[1]}));
    // AppendLoot, over a table that is there, and where nothing is.
    const auto mixed =
        row_of({{blk::kBarrel, R"({LootTable:"minecraft:chests/igloo_chest",note:{b:2}})"}, {blk::kStone, nullptr}});
    EXPECT_EQ(placed(*mixed, "x:loot"), (Strings{"{LootTable:\"minecraft:chests/simple_dungeon\",LootTableSeed:" + drawn[0] +
                                                     "L,components:{}," + barrel + "note:{b:2}," + at(0),
                                                 "{LootTable:\"minecraft:chests/simple_dungeon\",LootTableSeed:" + own(1) +
                                                     "L,components:{}," + sand + at(1),
                                                 drawn[1]}));
    // One of three at the most: of those that carried nothing, one. But what carries a tag has the rule's added to the compound
    // it carries, which is no other then than it was (CappedProcessor compares it with itself): it is none of those that count.
    const auto count = [&](const worldgen::LoadedTemplate& t) {
        const Strings all = placed(t, "x:capped");
        return std::ranges::count_if(all, [](const std::string& s) { return s.find("note:{a:1") != std::string::npos; });
    };
    EXPECT_EQ(count(*row_of({{blk::kBarrel, nullptr}, {blk::kBarrel, nullptr}, {blk::kBarrel, nullptr}})), 1);
    EXPECT_EQ(count(*row_of({{blk::kBarrel, "{}"}, {blk::kBarrel, "{}"}, {blk::kBarrel, "{}"}})), 3);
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
    EXPECT_EQ(wide.max_vertical, 4064);            // DimensionType.Y_SIZE
    EXPECT_EQ(wide.heightmap, wg::kOceanFloorWg);  // (MOTION_BLOCKING)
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

// ChunkGenerator.getFirstFreeHeight: a fluid counts for the two maps of the surface, and for no other.
TEST_F(PackStructures, AStartIsLaidOnWaterByTheMapsOfTheSurfaceAlone) {
    const std::pair<const char*, u32> kMaps[] = {
        {"WORLD_SURFACE_WG", wg::kWorldSurfaceWg}, {"WORLD_SURFACE", wg::kWorldSurfaceWg},
        {"OCEAN_FLOOR_WG", wg::kOceanFloorWg},     {"OCEAN_FLOOR", wg::kOceanFloorWg},
        {"MOTION_BLOCKING", wg::kOceanFloorWg},    {"MOTION_BLOCKING_NO_LEAVES", wg::kOceanFloorWg}};
    Strings files = {"template_pool/p=" + pool_of(single())};
    for (usize i = 0; i < std::size(kMaps); ++i)
        files.push_back("structure/s" + std::to_string(i) + "=" +
                        jigsaw_file(std::string(R"(,"project_start_to_heightmap":")") + kMaps[i].first + "\""));
    read(files);
    EXPECT_EQ(wrong, Strings{});
    for (usize i = 0; i < std::size(kMaps); ++i)
        EXPECT_EQ(jigsaw("x:s" + std::to_string(i)).heightmap, kMaps[i].second) << kMaps[i].first;

    // Where the sea is deep the one lies on it, and the other on its bed.
    const worldgen::NoiseWorld world(20261227);
    worldgen::Sampler sampler(world.noises(), false);
    i32 x = 0;
    const auto deep = [&] {
        return worldgen::base_height(world, sampler, x, 8, wg::kWorldSurfaceWg) -
               worldgen::base_height(world, sampler, x, 8, wg::kOceanFloorWg);
    };
    while (x < 16 * 2000 && deep() < 10) x += 16 * 8;
    ASSERT_GE(deep(), 10);
    const auto lowest = [&](const char* id) {
        worldgen::OwnStart start;
        EXPECT_TRUE(worldgen::start_anywhere({world}, worldgen::find_structure(id), x >> 4, 0, start)) << id;
        return start.start.start->pieces ? worldgen::pieces_of(*start.start.start, start.start.base)->box.y0 : 0;
    };
    EXPECT_GE(lowest("x:s1"), lowest("x:s4") + 5);
    EXPECT_EQ(lowest("x:s0"), lowest("x:s1"));
    EXPECT_EQ(lowest("x:s3"), lowest("x:s5"));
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

// ---------------------------------------------------------------------------- templates of packs

// A template of stone, so large, with these jigsaws.
struct JigsawOf {
    worldgen::Pos at;
    const char* faces;  // "east_up"
    std::string name, target, pool;
};
worldgen::LooseTemplate hall(i32 x, i32 y, i32 z, const std::vector<JigsawOf>& jigsaws) {
    worldgen::LooseTemplate t;
    t.size = {x, y, z};
    std::vector<worldgen::LooseTemplate::Block>& blocks = t.palettes.emplace_back();
    for (i32 h = 0; h < y; ++h)
        for (i32 a = 0; a < x; ++a)
            for (i32 b = 0; b < z; ++b) blocks.push_back({{a, h, b}, proto::gen::block::kStone, -1});
    for (const JigsawOf& j : jigsaws) {
        base::ByteBuf tag;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        w.put_string("id", "minecraft:jigsaw");
        w.put_string("name", j.name);
        w.put_string("target", j.target);
        w.put_string("pool", j.pool);
        w.put_string("joint", "aligned");
        w.put_string("final_state", "minecraft:gold_block");
        w.end_compound();
        const u32 block = world::find_block("minecraft:jigsaw");
        const world::BlockProperty p = world::block_property(block, 0);
        const auto at = std::ranges::find(p.values, std::string_view(j.faces));
        EXPECT_NE(at, p.values.end()) << j.faces;
        for (worldgen::LooseTemplate::Block& b : blocks)
            if (b.at.x == j.at.x && b.at.y == j.at.y && b.at.z == j.at.z)
                b.state = static_cast<u16>(world::block_info(block).first_state + (at - p.values.begin())),
                b.tag = static_cast<i32>(t.tags.size());
        t.tags.push_back({tag.data, tag.data + tag.len});
    }
    return t;
}
std::string file_of(const worldgen::LooseTemplate& t) {
    base::ByteBuf raw;
    server::write_template(t, raw);
    std::vector<u8> bytes;
    world::deflate_gzip({raw.data, raw.len}, bytes);
    return {bytes.begin(), bytes.end()};
}
std::string of_template(const std::string& id) {
    return R"({"weight":1,"element":{"element_type":"single_pool_element","location":")" + id +
           R"(","projection":"rigid","processors":"empty"}})";
}

struct PackTemplatesOfAWorld : PackStructures {
    // The boxes of the pieces that a structure comes to in the chunk 0, 0.
    static std::vector<worldgen::Box> pieces(std::string_view id) {
        static const worldgen::NoiseWorld world(20261227);
        return pieces(world, id);
    }
    static std::vector<worldgen::Box> pieces(const worldgen::NoiseWorld& world, std::string_view id) {
        worldgen::OwnStart start;
        std::vector<worldgen::Box> out;
        if (!worldgen::start_anywhere({world}, worldgen::find_structure(id), 0, 0, start)) return out;
        const worldgen::Piece* const p = worldgen::pieces_of(*start.start.start, start.start.base);
        for (u32 i = 0; i < start.start.start->pieces; ++i) out.push_back(p[i].box);
        return out;
    }
    static i32 volume(const worldgen::Box& b) { return (b.x1 - b.x0 + 1) * (b.y1 - b.y0 + 1) * (b.z1 - b.z0 + 1); }
};

// A hall with a door, and a room that is looked for by the door's name, which no jigsaw of the jar's has: two templates of a pack
// that know nothing of each other's words. And what stands for the pool the structure starts in stands for it there too.
TEST_F(PackTemplatesOfAWorld, StandWhereTheirJigsawsMeet) {
    const auto big = hall(
        5, 4, 5, {{{4, 1, 2}, "east_up", "x:hall", "x:door", "x:rooms"}, {{0, 1, 2}, "west_up", "x:hall", "x:gate", "x:rooms"}});
    const auto room = hall(3, 3, 3, {{{0, 1, 1}, "west_up", "x:door", "x:none", "minecraft:empty"}});
    const Strings files = {
        "template_pool/p=" + pool_of(of_template("x:hall")),
        "template_pool/rooms=" + pool_of(of_template("x:room")),
        "template_pool/q=" + pool_of(of_template("x:room")),
        "structure/two=" + jigsaw_file(),
        "structure/named=" + jigsaw_file(R"(,"start_jigsaw_name":"x:hall")"),
        "structure/unnamed=" + jigsaw_file(R"(,"start_jigsaw_name":"x:nobody")"),
        "structure/other=" + jigsaw_file(R"(,"pool_aliases":[{"type":"direct","alias":"x:p","target":"x:q"}])"),
        "structure/gone=" + jigsaw_file(R"(,"pool_aliases":[{"type":"direct","alias":"x:p","target":"x:nowhere"}])")};
    read(files, {"x/structure/hall.nbt=" + file_of(big), "x/structure/room.nbt=" + file_of(room)});
    ASSERT_EQ(wrong, Strings{});
    ASSERT_NE(worldgen::pack_templates, nullptr);
    EXPECT_EQ(worldgen::pack_templates->slots(), 2u);

    const std::vector<worldgen::Box> two = pieces("x:two");
    ASSERT_EQ(two.size(), 2u);  // (the gate leads to the same pool, whose room has no jigsaw of that name)
    EXPECT_EQ(volume(two[0]), 100);
    EXPECT_EQ(volume(two[1]), 27);
    EXPECT_FALSE(two[0].intersects(two[1]));
    EXPECT_EQ(two[1].y0, two[0].y0);
    worldgen::Box around = two[0];
    around.take_in(two[1]);
    EXPECT_EQ(std::max(around.x1 - around.x0, around.z1 - around.z0) + 1, 8);  // (door to door)

    EXPECT_EQ(pieces("x:named").size(), 2u);
    EXPECT_EQ(pieces("x:unnamed").size(), 0u);  // "No starting jigsaw {} found in start pool {}"
    const std::vector<worldgen::Box> other = pieces("x:other");
    ASSERT_EQ(other.size(), 1u);
    EXPECT_EQ(volume(other[0]), 27);
    EXPECT_EQ(pieces("x:gone").size(), 2u);  // ("orElse(startPool.value())")
}

// CornerConstraint: a function that has to lie so at so many corners of the box, of the start and of what is set against it.
TEST_F(PackTemplatesOfAWorld, StandWhereTheirCornersSuit) {
    const auto of = [](const std::string& id, const std::string& checks) {
        std::string its = of_template(id);
        return its.insert(its.size() - 2, ",\"corner_constraint\":" + checks);
    };
    const auto check = [](const std::string& density, const std::string& corners, const std::string& required, int padding = 0) {
        return R"([{"density_function":"x:height","acceptable_density":)" + density + ",\"corners\":\"" + corners +
               "\",\"required_corners\":" + required + ",\"padding\":" + std::to_string(padding) + "}]";
    };
    // (The hall's lowest blocks lie at y = 2 and its highest at 5, the room's at 2 and 4.)
    const auto big = hall(5, 4, 5, {{{4, 1, 2}, "east_up", "x:hall", "x:door", "x:rooms"}});
    const auto room = hall(3, 3, 3, {{{0, 1, 1}, "west_up", "x:door", "x:none", "minecraft:empty"}});
    const Strings templates = {"x/structure/hall.nbt=" + file_of(big), "x/structure/room.nbt=" + file_of(room),
                               R"(x/worldgen/density_function/height.json={"type":"gradient","axis":"y","from_coordinate":-1024,)"
                               R"("to_coordinate":1024,"from_value":-1024,"to_value":1024})"};
    const std::string always = check("[-99,99]", "all", "8");
    const struct {
        std::string hall, room;
        usize pieces;
    } kCases[] = {{always, always, 2},
                  {check("2", "bottom", "4"), always, 2},
                  {check("2", "bottom", "4", 1), always, 0},
                  {check("1", "bottom", "4", 1), always, 2},
                  {check("[2,2]", "all", "[1,4]"), always, 2},
                  {check("[2,9]", "all", "[1,4]"), always, 0},
                  {always, check("4", "top", R"({"min_inclusive":4,"max_inclusive":4})"), 2},
                  {always, check("[5,9]", "top", "[1,4]"), 1}};
    for (const auto& c : kCases) {
        read({"template_pool/p=" + pool_of(of("x:hall", c.hall)), "template_pool/rooms=" + pool_of(of("x:room", c.room)),
              "structure/two=" + jigsaw_file()},
             templates);
        ASSERT_EQ(wrong, Strings{});
        const worldgen::NoiseWorld world(20261227);
        EXPECT_EQ(pieces(world, "x:two").size(), c.pieces) << c.hall << "\n" << c.room;
    }
    for (const std::string& none : {check("[3,2]", "all", "8"), check("2", "all", "9"), check("2", "all", "0"),
                                    check("2", "top", "[1,5]"), check("2", "side", "1"), check("2", "all", "8", 9),
                                    std::string("[]"), std::string(R"([{"density_function":"x:nobody"}])")}) {
        read({"template_pool/p=" + pool_of(of("x:hall", none)), "structure/two=" + jigsaw_file()}, templates);
        ASSERT_FALSE(wrong.empty()) << none;
        EXPECT_TRUE(wrong[0].starts_with("x:p: ")) << wrong[0];
    }
}

// A structure of a size of nought is none: vanilla hands over not even its first piece (JigsawPlacement.addPieces).
TEST_F(PackTemplatesOfAWorld, NothingStandsOfASizeOfNought) {
    std::string none = jigsaw_file();
    none.replace(none.find("\"size\":3"), 8, "\"size\":0");
    read({"template_pool/p=" + pool_of(of_template("x:hut")), "structure/some=" + jigsaw_file(), "structure/none=" + none},
         {"x/structure/hut.nbt=" + file_of(hall(3, 3, 3, {}))});
    ASSERT_EQ(wrong, Strings{});
    EXPECT_EQ(pieces("x:some").size(), 1u);
    EXPECT_EQ(pieces("x:none").size(), 0u);
}

// The jigsaws of a list are those of its first element, which may be a list, whose first may be one.
TEST_F(PackTemplatesOfAWorld, AListWithinAListHasTheJigsawsOfTheFirst) {
    const auto list = [](const std::string& of) {
        return R"({"element_type":"list_pool_element","projection":"rigid","elements":[)" + of + "]}";
    };
    const std::string one =
        R"({"element_type":"single_pool_element","location":"x:hall","projection":"rigid","processors":"empty"})";
    read({"template_pool/p=" + pool_of(R"({"weight":1,"element":)" + list(list(list(one))) + "}"),
          "template_pool/rooms=" + pool_of(of_template("x:room")), "structure/a=" + jigsaw_file()},
         {"x/structure/hall.nbt=" + file_of(hall(5, 4, 5, {{{4, 1, 2}, "east_up", "x:hall", "x:door", "x:rooms"}})),
          "x/structure/room.nbt=" + file_of(hall(3, 3, 3, {{{0, 1, 1}, "west_up", "x:door", "x:none", "minecraft:empty"}}))});
    ASSERT_EQ(wrong, Strings{});
    EXPECT_EQ(pieces("x:a").size(), 2u);
}

// Three thousand jigsaws in one template, each of a priority of its own, that lead to a template with as many: sorted as vanilla
// sorts them, the highest first - and at once. (By insertion this took minutes.)
TEST_F(PackTemplatesOfAWorld, ManyJigsawsAreSortedAtOnce) {
    worldgen::LooseTemplate many = hall(60, 1, 60, {});
    many.tags.clear();
    const u32 block = world::find_block("minecraft:jigsaw");
    const world::BlockProperty faces = world::block_property(block, 0);
    const auto up = std::ranges::find(faces.values, std::string_view("up_north"));
    for (worldgen::LooseTemplate::Block& b : many.palettes[0]) {
        if (b.at.z >= 50) continue;
        base::ByteBuf tag;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        w.put_string("name", "x:a"), w.put_string("target", "x:nobody"), w.put_string("pool", "x:p");
        w.put_int("selection_priority", static_cast<i32>((many.tags.size() * 7919) % 100'003));
        w.end_compound();
        b.state = static_cast<u16>(world::block_info(block).first_state + (up - faces.values.begin()));
        b.tag = static_cast<i32>(many.tags.size());
        many.tags.push_back({tag.data, tag.data + tag.len});
    }
    read({"template_pool/p=" + pool_of(of_template("x:many")), "structure/a=" + jigsaw_file()},
         {"x/structure/many.nbt=" + file_of(many)});
    ASSERT_EQ(wrong, Strings{});
    // (Of the processor's time, for other programs run beside this one. By insertion it was minutes.)
    const std::clock_t began = std::clock();
    EXPECT_EQ(pieces("x:a").size(), 1u);
    EXPECT_LT(std::clock() - began, 30 * CLOCKS_PER_SEC);
}

// The jar's own code places a pack's template of that name, and the world's own `generated/` is ahead of every pack.
TEST_F(PackTemplatesOfAWorld, TakeThePlaceOfTheJars) {
    const u32 igloo = worldgen::find_template("minecraft:igloo/top");
    const worldgen::Pos jars = worldgen::template_size(igloo);
    const Strings files = {"template_pool/p=" + pool_of(single()), "structure/a=" + jigsaw_file()};
    read(files, {"minecraft/structure/igloo/top.nbt=" + file_of(hall(2, 9, 3, {}))});
    ASSERT_EQ(wrong, Strings{});
    EXPECT_EQ(worldgen::template_size(igloo).y, 9);
    ASSERT_EQ(pieces("x:a").size(), 1u);
    EXPECT_EQ(volume(pieces("x:a")[0]), 54);
    const std::string of_the_pack = made.made_of;
    EXPECT_NE(of_the_pack.find("template minecraft:igloo/top "), std::string::npos);
    // (Who asks for a template by its name in a command has the packs' of this moment: server/templates.hpp. These are the
    // jar's.)
    worldgen::LooseTemplate own;
    worldgen::take_template(igloo, own);
    EXPECT_EQ(own.size.y, jars.y);

    std::filesystem::create_directories(dir.path + "/world/generated/minecraft/structure/igloo");
    std::ofstream(dir.path + "/world/generated/minecraft/structure/igloo/top.nbt", std::ios::binary)
        << file_of(hall(2, 11, 3, {}));
    made.world_dir = dir.path + "/world";
    read(files, {"minecraft/structure/igloo/top.nbt=" + file_of(hall(2, 9, 3, {}))});
    EXPECT_EQ(worldgen::template_size(igloo).y, 11);
    EXPECT_NE(made.made_of, of_the_pack);  // (a world that is made of another has another word)
    made.world_dir.clear();
    read({});
    EXPECT_EQ(worldgen::template_size(igloo).y, jars.y);
    EXPECT_EQ(worldgen::pack_templates, nullptr);
}

// getMaxSize is asked of a pool whose templates nobody has read yet: a low piece is given the height of what is set into it.
TEST_F(PackTemplatesOfAWorld, APoolIsAsTallAsItsTallest) {
    const auto low = hall(
        5, 3, 5,
        {{{0, 0, 2}, "west_up", "x:side", "x:none", "minecraft:empty"}, {{2, 1, 2}, "up_north", "x:low", "x:in", "x:towers"}});
    const auto seen = [&](const char* hack) {
        read({"template_pool/p=" + pool_of(of_template("x:foot")), "template_pool/lows=" + pool_of(of_template("x:low")),
              "template_pool/towers=" + pool_of(of_template("x:tower") + "," + of_template("x:hut")),
              std::string("structure/s=") +
                  R"({"type":"jigsaw","biomes":"plains","step":"surface_structures","spawn_overrides":{},"start_pool":"x:p",)"
                  R"("size":1,"start_height":{"absolute":3},"max_distance_from_center":80,"use_expansion_hack":)" +
                  std::string(hack) + "}"},
             {"x/structure/foot.nbt=" + file_of(hall(3, 2, 3, {{{2, 0, 1}, "east_up", "x:foot", "x:side", "x:lows"}})),
              "x/structure/low.nbt=" + file_of(low), "x/structure/tower.nbt=" + file_of(hall(1, 12, 1, {})),
              "x/structure/hut.nbt=" + file_of(hall(1, 4, 1, {}))});
        EXPECT_EQ(wrong, Strings{});
        const std::vector<worldgen::Box> all = pieces("x:s");
        return all.size() == 2 ? all[1].y1 - all[1].y0 + 1 : -1;
    };
    EXPECT_EQ(seen("false"), 3);
    EXPECT_EQ(seen("true"), 14);  // "newSize = max(expandTo + 1, ...); encapsulate(minY + newSize)": thirteen up from the lowest
}

// A pool's element may be any placed feature, one of a pack's too: in the pool, in what is fallen back to, behind an alias.
TEST_F(PackStructures, APoolMayHaveAFeatureOfAPack) {
    const std::string feature =
        R"({"weight":1,"element":{"element_type":"feature_pool_element","feature":"x:hay","projection":"rigid"}})";
    read({R"(placed_feature/hay={"feature":{"type":"no_op"},"placement":[]})", "template_pool/p=" + pool_of(single()),
          "template_pool/hay=" + pool_of(feature), "template_pool/behind=" + pool_of(single(), "\"x:hay\""),
          "structure/a=" + jigsaw_file(), "structure/b=" + jigsaw_file("", "\"x:hay\""),
          "structure/c=" + jigsaw_file("", "\"x:behind\""),
          "structure/e=" + jigsaw_file(R"(,"pool_aliases":[{"type":"direct","alias":"x:any","target":"x:hay"}])")});
    EXPECT_EQ(wrong, Strings{});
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

// While files are read - a trade's, that has a map to a structure of its pack's - the names are those of this run already.
TEST_F(PackStructures, HaveTheirNamesAheadOfTheirRows) {
    read({"template_pool/p=" + pool_of(single()), "structure/a=" + jigsaw_file(), "structure/b=" + jigsaw_file()});
    const u32 a = worldgen::find_structure("x:a"), b = worldgen::find_structure("x:b");
    ASSERT_NE(a, ~0u);
    tables.undo();  // (as it is before the rows are put in place)
    ASSERT_EQ(worldgen::find_structure("x:b"), ~0u);
    EXPECT_EQ(server::registry_entry("minecraft:worldgen/structure", "x:a"), static_cast<i32>(a));
    EXPECT_EQ(server::registry_entry("minecraft:worldgen/structure", "x:b"), static_cast<i32>(b));
    EXPECT_EQ(server::registry_entry("minecraft:worldgen/structure", "minecraft:igloo"),
              static_cast<i32>(worldgen::find_structure("minecraft:igloo")));
    EXPECT_EQ(server::registry_entry("minecraft:worldgen/structure", "x:c"), -1);
}

// ...and without a pack a name of the game's is found in every registry that a condition may name, as most servers are: some of
// those have no names of their own then, for nobody has counted them.
TEST(PackStructuresOracle, WithoutAPackEveryNameIsFound) {
    for (const auto& [registry, name] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
             {"minecraft:item", "minecraft:stick"},
             {"minecraft:block", "minecraft:stone"},
             {"minecraft:entity_type", "minecraft:pig"},
             {"minecraft:worldgen/biome", "minecraft:plains"},
             {"minecraft:worldgen/structure", "minecraft:igloo"},
             {"minecraft:fluid", "minecraft:water"},
             {"minecraft:enchantment", "minecraft:sharpness"},
             {"minecraft:potion", "minecraft:swiftness"},
             {"minecraft:mob_effect", "minecraft:speed"},
             {"minecraft:instrument", "minecraft:ponder_goat_horn"},
             {"minecraft:damage_type", "minecraft:lava"},
             {"minecraft:jukebox_song", "minecraft:cat"},
             {"minecraft:trim_material", "minecraft:gold"},
             {"minecraft:trim_pattern", "minecraft:sentry"},
             {"minecraft:villager_type", "minecraft:plains"},
             {"minecraft:world_clock", "minecraft:overworld"},
             {"minecraft:map_decoration_type", "minecraft:red_x"},
             {"minecraft:attribute", "minecraft:scale"}}) {
        EXPECT_GE(server::registry_entry(registry, name), 0) << registry;
        EXPECT_EQ(server::registry_entry(registry, "x:none"), -1) << registry;
    }
}

// What a world keeps of its structures are the game's own that this server makes: not a pack's, which is there or is not at each
// start, and all of the game's though a pack has taken one away.
TEST_F(PackStructures, AWorldIsHeldToTheGamesOwnAlone) {
    const base::Bits before = worldgen::own_structures();
    read({"template_pool/p=" + pool_of(single()), "structure/a=" + jigsaw_file()});
    ASSERT_NE(worldgen::find_structure("x:a"), ~0u);
    EXPECT_TRUE(worldgen::own_structures() == before);
    EXPECT_FALSE(worldgen::own_structures().has(worldgen::find_structure("x:a")));
    EXPECT_GE(worldgen::find_structure("x:a"), worldgen::own_structure_count());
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
