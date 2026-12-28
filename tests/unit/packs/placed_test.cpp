// SPDX-License-Identifier: GPL-3.0-or-later
// worldgen/feature/, worldgen/placed_feature/ and worldgen/block_state_provider/ of data packs
// (server/packs/read/feature_rows.cpp, features.cpp, tree_features.cpp, state_providers.cpp): read as the jar's files they make
// the program's rows.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/live.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "placed_said.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/feature_rows.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/template_rows.hpp"
#include "server/packs/tags.hpp"
#include "server/templates.hpp"
#include "world/block.hpp"
#include "world/region.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/region.hpp"
#include "worldgen/shape.hpp"

namespace server::packs {

using namespace pack_numbers;
namespace {

using placed_said::Said;
using Texts = std::map<std::string, std::string>;

// Of every feature and placed feature that has a name what it is, by that.
Texts all_said() {
    Said said;
    Texts out;
    for (const ft::NamedFeature& f : ft::kNamedFeatures) out["feature " + std::string(f.name)] = said.feature(f.feature);
    for (u32 row = 0; row < std::size(ft::kPlacedNames); ++row)
        if (!ft::kPlacedNames[row].empty()) out["placed " + std::string(ft::kPlacedNames[row])] = said.placed(row);
    return out;
}

// The tables with what was read, for as long as this is there.
struct InPlace {
    Once& made;
    base::LiveTables tables;
    explicit InPlace(Once& once) : made(once) {
        made.features->put(made.rows), made.features.reset();
        made.world->done(), made.world.reset();
        if (made.templates) made.templates->put(made), made.templates.reset();
        tables.apply(made.rows.patches());
    }
};

// What bone meal finds in a placed feature (ft::kPlacedMeal), by the features' names.
std::vector<std::string> meals_of(u32 row) {
    std::vector<std::string> out;
    const ft::MealList& list = ft::kPlacedMeal[row];
    for (u32 i = list.first; i < list.first + list.count; ++i) {
        const auto of = std::ranges::find(ft::kNamedFeatures, ft::kMealFeatures[i], &ft::NamedFeature::feature);
        out.emplace_back(of != std::end(ft::kNamedFeatures) ? of->name : std::string_view("?"));
    }
    return out;
}

// Where two differ, with what stands around it.
std::string first_difference(const std::string& a, const std::string& b) {
    usize i = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i]) ++i;
    const usize from = i > 120 ? i - 120 : 0;
    return "\n   made: ..." + a.substr(from, 240) + "\n    jar: ..." + b.substr(from, 240);
}

}  // namespace

// Each of the jar's files makes what the generator made of it - in rows of its own, behind the program's.
TEST(PlacedOracle, OfTheJarsFilesAreWhatTheProgramHas) {
    const Texts own = all_said();
    ASSERT_GT(own.size(), 450u);
    std::vector<std::vector<std::string>> meals;
    for (u32 row = 0; row < std::size(ft::kPlaced); ++row) meals.push_back(meals_of(row));
    ASSERT_GT(std::ranges::count_if(meals, [](const auto& m) { return !m.empty(); }), 10);
    oracle::Jar jar;
    Once made;
    read_placed_features(jar.reading(), made);
    ASSERT_TRUE(made.features);
    const InPlace there(made);
    ASSERT_GT(std::size(ft::kPlaced), std::size(ft::jar::kPlaced));
    Texts now = all_said();
    u32 differ = 0;
    for (const auto& [name, text] : own) {
        ASSERT_TRUE(now.contains(name)) << name;
        if (now[name] != text && ++differ <= 12) ADD_FAILURE() << name << first_difference(now[name], text);
    }
    EXPECT_EQ(differ, 0u) << "of " << own.size();
    for (u32 row = 0; row < std::size(ft::jar::kPlaced); ++row) {
        EXPECT_EQ(ft::kPlacedNames[row], ft::jar::kPlacedNames[row]);
        if (!ft::kPlacedNames[row].empty()) {
            EXPECT_EQ(meals_of(row), meals[row]) << ft::kPlacedNames[row];
            EXPECT_EQ(ft::kPlacedSame[row], ft::jar::kPlacedSame[row]) << ft::kPlacedNames[row];
        }
    }
}

// ...and once more under names of a pack's, which nothing can know by their number or by their name.
TEST(PlacedOracle, OfTheSameFilesInAPackAreTheSame) {
    const Texts own = all_said();
    oracle::Twice twice({"worldgen/feature", "worldgen/placed_feature", "worldgen/block_state_provider"});
    Once made;
    read_placed_features(twice.reading(), made);
    ASSERT_TRUE(made.features);
    const InPlace there(made);
    Texts now = all_said();
    ASSERT_EQ(now.size(), 2 * own.size());
    u32 differ = 0;
    for (const auto& [name, text] : own) {
        std::string mine = name;
        mine.replace(mine.find("minecraft:"), 10, "x:");
        ASSERT_TRUE(now.contains(mine)) << mine;
        if (now[mine] != text && ++differ <= 12) ADD_FAILURE() << mine << first_difference(now[mine], text);
    }
    EXPECT_EQ(differ, 0u) << "of " << own.size();
}

namespace {

namespace blk = proto::gen::block;
namespace hm = world::heightmap;
using world::BlockState;

constexpr i32 kFloor = 64;  // the first free height over the ground of what follows

// Nine chunks of stone up to y 62, grass on it and air above; from y 20 to y 40 a cave, and a pool of three blocks' depth from x
// 9 on.
class Ground {
  public:
    Ground() {
        constexpr auto& kPreset = worldgen::settings::jar::kPresets[worldgen::settings::preset::kOverworld];
        std::vector<u16> states(4096);
        for (u32 i = 0; i < 9; ++i) {
            auto c = std::make_unique<world::GenChunk>();
            c->x = static_cast<i32>(i % 3) - 1, c->z = static_cast<i32>(i / 3) - 1;
            c->sections_count = static_cast<u8>(kPreset.level_height / 16);
            for (u32 si = 0; si < c->sections_count; ++si) {
                for (u32 at = 0; at < 4096; ++at) {
                    const i32 y = kPreset.level_min_y + static_cast<i32>(si * 16 + (at >> 8));
                    const bool pool = c->x == 0 && c->z == 0 && (at & 15) > 8 && y >= kFloor - 3;
                    states[at] = static_cast<u16>(y >= kFloor || (y >= 20 && y < 40) ? world::kAir
                                                  : pool                             ? blk::kWater
                                                  : y == kFloor - 1                  ? blk::kGrassBlock
                                                                                     : blk::kStone);
                }
                c->sections[si].assign(c->alloc, states.data());
            }
            std::fill_n(c->cells, world::kMaxSections * 64, u16{3});
            c->biomes_present.set(3);
            worldgen::prime_heightmaps(*c, (1u << hm::kCount) - 1);
            std::memcpy(heights_[i], c->height, sizeof heights_[i]);
            chunks_[i] = c.get(), owned_.push_back(std::move(c));
        }
        begin();
    }
    ~Ground() { region->discard(); }
    // As it was made: nothing has been placed.
    void again() {
        region->discard(), region.reset();
        for (u32 i = 0; i < 9; ++i) {
            world::GenChunk& c = *chunks_[i];
            std::memcpy(c.height, heights_[i], sizeof heights_[i]);
            c.marks.clear(), c.block_ticks.clear(), c.fluid_ticks.clear(), c.block_entities.clear();
            c.tags.clear(), c.notes.clear(), c.entities.clear();
            c.entity_count = 0;
        }
        begin();
    }

    // Where the placed feature sets which blocks, as they are when it is through.
    using Set = std::map<std::array<i32, 3>, BlockState>;
    Set place(u32 placed, i64 seed = 1, worldgen::Pos origin = {4, kFloor, 4}) {
        return run(seed, [&](worldgen::Decorator& d, worldgen::FeatureRandom& random) {
            return d.place(placed, random, origin, nullptr);
        });
    }
    Set place_feature(u32 feature, i64 seed, worldgen::Pos origin) {
        return run(seed, [&](worldgen::Decorator& d, worldgen::FeatureRandom& random) {
            return d.place_feature(feature, random, origin);
        });
    }

    std::optional<worldgen::Region> region;
    bool placed_something = false, spent = false;
    i64 next = 0;  // what its source gives afterwards

  private:
    void begin() {
        region.emplace(work_, world_, chunks_, -1, -1, 3, 3);
        region->begin(0, 0);
        region->set_log(&folded_), region->set_trace(&trace_);
    }
    template <class F>
    Set run(i64 seed, F&& place) {
        trace_.clear();
        worldgen::Decorator decorator(*region, features_);
        worldgen::FeatureRandom random{worldgen::XoroshiroRandom(seed)};
        const worldgen::Region::Share all(*region, worldgen::Region::kFeatureWork);
        placed_something = place(decorator, random);
        next = random.next_long();
        spent = region->spent();
        Set out;
        for (usize i = 0; i + 3 < trace_.size(); i += 4)
            out[{trace_[i], trace_[i + 1], trace_[i + 2]}] = region->block(trace_[i], trace_[i + 1], trace_[i + 2]);
        return out;
    }
    static const worldgen::NoiseWorld& overworld() {
        static const worldgen::NoiseWorld its(1);
        return its;
    }
    const worldgen::NoiseWorld& world_ = overworld();
    worldgen::RegionWork work_;
    worldgen::FeatureWork features_;
    std::vector<std::unique_ptr<world::GenChunk>> owned_;
    world::GenChunk* chunks_[9] = {};
    decltype(world::GenChunk::height) heights_[9];  // as the ground has them
    u64 folded_ = 0;
    std::vector<i32> trace_;
};

struct PackPlaced : PackNumbers {
    std::unique_ptr<Run> registries;
    std::shared_ptr<const proto::Tags> tags;
    std::unique_ptr<Once> made;
    std::unique_ptr<InPlace> there;
    std::vector<Problems::Wrong> wrong;

    ~PackPlaced() override { there.reset(), registries.reset(); }

    void read(const Strings& on) {
        there.reset(), made.reset(), registries.reset(), wrong.clear();
        registries = run(on);
        const Resources files = laid(on);
        const Numbers numbers;
        const Compilation lines;
        Problems problems(files);
        made = std::make_unique<Once>();
        tags = read_tags(&files, numbers, nullptr);
        const proto::ThreadTags of_these_packs(tags.get());
        read_placed_features(Reading{files, numbers, problems, lines, nullptr, tags.get()}, *made);
        wrong.assign(problems.all().begin(), problems.all().end());
        if (made->features) there = std::make_unique<InPlace>(*made);
    }
    std::string why(std::string_view id) const {
        for (const Problems::Wrong& w : wrong)
            if (w.id == id) return w.what.empty() ? "?" : w.what;
        return {};
    }
    static u32 placed(std::string_view name) {
        for (u32 row = 0; row < std::size(ft::kPlacedNames); ++row)
            if (ft::kPlacedNames[row] == name) return row;
        ADD_FAILURE() << name;
        return 0;
    }
    static std::string feature(const std::string& name, const std::string& json) {
        return "x/worldgen/feature/" + name + ".json=" + json;
    }
    // A placed feature of the name: where it is said, of the feature that is written out in it.
    static std::string put_at(const std::string& name, const std::string& feature, const std::string& placement = {}) {
        return "x/worldgen/placed_feature/" + name + R"(.json={"feature":)" + feature + R"(,"placement":[)" + placement + "]}";
    }
    static std::string block(const std::string& provider) { return R"({"type":"simple_block","to_place":)" + provider + "}"; }
    static BlockState first_of(std::string_view name) {
        const u32 block = world::find_block(name);
        EXPECT_NE(block, world::kNoId) << name;
        return static_cast<BlockState>(world::block_info(block).default_state);
    }
};

// ---- the oracle, in the world

// What the jar's features do is held to vanilla (WorldgenFeature.*). Read again out of a pack, each does it to the block - though
// its rows have none of the tables that the generator makes of the states which the jar's name, and a block's own rules answer.
void do_the_same() {
    oracle::Twice twice({"worldgen/feature", "worldgen/placed_feature"});
    Once made;
    read_placed_features(twice.reading(), made);
    const InPlace there(made);
    u32 placed = 0, differ = 0;
    Ground one, other;
    for (const ft::NamedFeature& jar : ft::kNamedFeatures) {
        if (!jar.name.starts_with("minecraft:")) continue;
        const std::string mine = "x:" + std::string(jar.name.substr(10));
        const auto own = std::ranges::find(ft::kNamedFeatures, mine, &ft::NamedFeature::name);
        ASSERT_NE(own, std::end(ft::kNamedFeatures)) << mine;
        ASSERT_NE(own->feature, jar.feature);
        constexpr worldgen::Pos kAt[] = {{4, kFloor, 4}, {4, 20, 4}, {4, 39, 4}, {11, kFloor - 3, 8}, {4, 50, 4}};
        for (const worldgen::Pos& at : kAt)
            for (i64 seed = 1; seed <= 3; ++seed) {
                one.again(), other.again();
                const Ground::Set a = one.place_feature(jar.feature, seed, at), b = other.place_feature(own->feature, seed, at);
                placed += !a.empty();
                EXPECT_FALSE(one.spent) << jar.name;
                if (a == b && one.next == other.next && one.placed_something == other.placed_something) continue;
                if (++differ <= 12)
                    ADD_FAILURE() << jar.name << " at y " << at.y << ", seed " << seed << ": " << a.size() << " blocks, and "
                                  << b.size() << " of a pack's";
            }
    }
    EXPECT_EQ(differ, 0u);
    EXPECT_GT(placed, 1000u);
}

// ---- packs by hand

const std::string kStone = R"({"type":"simple_block","to_place":{"id":"stone"}})";

}  // namespace

TEST(PlacedOracle, InTheWorldTheyDoTheSame) { do_the_same(); }

// How far the jar's placed features lie one within another: placing them is as deep a call, and kDeepest is what a pack's may be.
TEST(PlacedOracle, TheJarsAreFewWithinOneAnother) {
    const auto placed_depth = [](auto&& self, u32 row) -> u32 {
        const ft::Feature& f = ft::kFeatures[ft::kPlaced[row].feature];
        u32 deep = 0;
        const auto more = [&](u32 of) { deep = std::max(deep, 1 + self(self, of)); };
        switch (f.type) {
            case ft::FeatureType::kRandomSelector:
                for (u32 i = f.a; i < f.a + f.b; ++i) more(ft::kChances[i].placed);
                more(f.c);
                break;
            case ft::FeatureType::kSimpleRandomSelector:
            case ft::FeatureType::kSequence:
            case ft::FeatureType::kOverlay:
                for (u32 i = f.a; i < f.a + f.b; ++i) more(ft::kPlacedLists[i]);
                break;
            case ft::FeatureType::kRandomBooleanSelector: more(f.a), more(f.b); break;
            case ft::FeatureType::kVegetationPatch: more(ft::kPatches[f.a].vegetation); break;
            case ft::FeatureType::kRootSystem: more(ft::kRootSystems[f.a].tree); break;
            default: break;
        }
        return deep;
    };
    u32 deepest = 0;
    for (u32 row = 0; row < std::size(ft::kPlaced); ++row) deepest = std::max(deepest, placed_depth(placed_depth, row));
    EXPECT_GE(deepest, 2u);
    EXPECT_LE(deepest, 5u);
}

// The types, the fields and the ways of writing them that none of the jar's files has, each in the world: what stands where.
TEST_F(PackPlaced, WhatNoFileOfTheJarsSays) {
    put("a",
        {// ---- types of features
         put_at("layer", R"({"type":"fill_layer","height":130,"state":{"id":"glass"}})"),
         put_at(
             "replaced",
             R"({"type":"replace_single_block","targets":[{"target":{"predicate_type":"block_match","block":"dirt"},"state":{"id":"glass"}},)"
             R"({"target":{"predicate_type":"tag_match","tag":"base_stone_overworld"},"state":{"id":"clay"}}]})",
             R"({"type":"offset","x":0,"y":-2,"z":0})"),
         // ---- predicates
         put_at("in_biome", kStone,
                R"({"type":"block_predicate_filter","predicate":{"type":"matching_biomes","biomes":"#is_overworld"}})"),
         put_at("in_no_biome", kStone, R"({"type":"block_predicate_filter","predicate":{"type":"matching_biomes","biomes":[]}})"),
         put_at("free", kStone, R"({"type":"block_predicate_filter","predicate":{"type":"unobstructed","offset":[0,1,0]}})"),
         put_at(
             "never", kStone,
             R"({"type":"block_predicate_filter","predicate":{"type":"not","predicate":{"type":"any_of","predicates":[{"type":"true"}]}}})"),
         put_at("none_of_any", kStone, R"({"type":"block_predicate_filter","predicate":{"type":"any_of","predicates":[]}})"),
         put_at("all_of_none", kStone, R"({"type":"block_predicate_filter","predicate":{"type":"all_of","predicates":[]}})"),
         // ---- providers
         put_at("copied", block(R"({"type":"copy_properties","source":{"id":"oak_log","properties":{"axis":"x"}}})")),
         put_at("named", block("\"x:mine\"")),
         R"(x/worldgen/block_state_provider/mine.json={"type":"weighted","entries":[{"data":"clay","weight":1}]})",
         // ---- a block that no table of the jar's knows how it stays: by its own rule
         put_at("door", block(R"({"id":"birch_door"})")),
         put_at("door_in_the_air", block(R"({"id":"birch_door"})"), R"({"type":"offset","x":0,"y":9,"z":0})"),
         put_at("carpet", block(R"({"id":"pale_moss_carpet"})")), put_at("torch", block(R"({"id":"torch"})")),
         put_at("torch_in_the_air", block(R"({"id":"torch"})"), R"({"type":"offset","x":0,"y":1,"z":0})"),
         // ---- ways of writing
         put_at("inline", R"({"type":"sequence","features":[{"feature":)" + kStone +
                              R"(,"placement":[]},{"feature":"x:clay","placement":[{"type":"offset","x":1,"y":0,"z":0}]}]})"),
         feature("clay", block(R"({"id":"clay"})")), put_at("of_a_tag", R"({"type":"sequence","features":"#x:some"})"),
         R"(x/tags/worldgen/placed_feature/some.json={"values":["x:inline","x:layer"]})",
         put_at("of_an_empty_tag", R"({"type":"sequence","features":"#x:none"})"),
         R"(x/tags/worldgen/placed_feature/none.json={"values":[]})",
         put_at("one", R"({"type":"sequence","features":"x:inline"})"),
         // ---- positions
         put_at("fixed", kStone, R"({"type":"fixed_placement","positions":[[1,70,1],[1,71,1],[400,70,1],[2000000000,70,1]]})"),
         put_at("edges", kStone, R"({"type":"cuboid","xz_size":3,"y_size":3,"include_interior":false})"),
         put_at("interior", kStone, R"({"type":"cuboid","xz_size":3,"y_size":3,"include_edges":false})"),
         // ---- how far over the ground or under it, with one end alone: the other is an int's own, and with the ground's height
         // that is more than an int holds
         put_at("over", kStone, R"({"type":"surface_relative_threshold_filter","heightmap":"OCEAN_FLOOR_WG","min_inclusive":0})"),
         put_at("under", kStone,
                R"({"type":"surface_relative_threshold_filter","heightmap":"OCEAN_FLOOR_WG","max_inclusive":-1})"),
         // ---- rules that draw, one within another
         put_at(
             "drawn",
             R"({"type":"replace_single_block","targets":[{"target":{"predicate_type":"random_blockstate_match","block_state":{"id":"stone"},"probability":1.0},"state":{"id":"clay"}}]})",
             R"({"type":"offset","x":0,"y":-2,"z":0})")});
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].id << ": " << wrong[0].what;
    ASSERT_TRUE(there);
    const BlockState stone = blk::kStone, clay = first_of("minecraft:clay"), glass = first_of("minecraft:glass");
    const auto set = [&](std::string_view name, i64 seed = 1) {
        Ground ground;
        Ground::Set all = ground.place(placed(name), seed);
        EXPECT_FALSE(ground.spent) << name;
        return all;
    };
    using Set = Ground::Set;
    const Set here{{{4, kFloor, 4}, stone}};
    const Set layer = set("x:layer");
    EXPECT_EQ(layer.size(), 256u);
    EXPECT_TRUE(std::ranges::all_of(layer, [&](const auto& s) { return s.first[1] == 66 && s.second == glass; }));
    EXPECT_EQ(set("x:replaced"), (Set{{{4, kFloor - 2, 4}, clay}}));
    EXPECT_EQ(set("x:drawn"), (Set{{{4, kFloor - 2, 4}, clay}}));
    EXPECT_EQ(set("x:in_biome"), here);
    EXPECT_EQ(set("x:in_no_biome"), Set{});
    EXPECT_EQ(set("x:free"), here);
    EXPECT_EQ(set("x:never"), Set{});
    EXPECT_EQ(set("x:none_of_any"), Set{});
    EXPECT_EQ(set("x:all_of_none"), here);
    EXPECT_EQ(set("x:named"), (Set{{{4, kFloor, 4}, clay}}));
    // What is there is air, which has none of a log's properties: the source as it is.
    EXPECT_EQ(set("x:copied"), (Set{{{4, kFloor, 4}, world::with_property(first_of("minecraft:oak_log"), "axis", 0)}}));
    EXPECT_EQ(set("x:door"), (Set{{{4, kFloor, 4}, first_of("minecraft:birch_door")}}))
        << "SimpleBlockFeature: of what has two halves a DoublePlantBlock alone gets both";
    EXPECT_EQ(set("x:door_in_the_air"), Set{});
    EXPECT_EQ(set("x:torch"), (Set{{{4, kFloor, 4}, first_of("minecraft:torch")}}));
    EXPECT_EQ(set("x:torch_in_the_air"), Set{});
    EXPECT_EQ(set("x:carpet").count({4, kFloor, 4}), 1u);
    const Set both{{{4, kFloor, 4}, stone}, {{5, kFloor, 4}, clay}};
    EXPECT_EQ(set("x:inline"), both);
    EXPECT_EQ(set("x:one"), both);
    EXPECT_EQ(set("x:of_a_tag").size(), 2u + 256u);
    EXPECT_EQ(set("x:of_an_empty_tag"), Set{});
    // FixedPlacement: those of the chunk that is asked about.
    EXPECT_EQ(set("x:fixed"), (Set{{{1, 70, 1}, stone}, {{1, 71, 1}, stone}}));
    EXPECT_EQ(set("x:over"), here);
    EXPECT_EQ(set("x:under"), Set{});
    // Of a cuboid from nought to three each way - four across -: without its inside, and without its twelve edges.
    EXPECT_EQ(set("x:edges").size(), 64u - 8u);
    EXPECT_EQ(set("x:interior").size(), 64u - 32u);
}

// A mistake is said of the file that it is in, once, whoever names that - and one who names it is handed what places nothing.
TEST_F(PackPlaced, AMistakeIsSaidOfItsFile) {
    const auto with = [](const std::string& name, const std::string& placement) { return put_at(name, kStone, placement); };
    const auto of = [](const std::string& name, const std::string& feature_json) { return put_at(name, feature_json); };
    struct Bad {
        std::string file, says;
    };
    const std::vector<Bad> bad = {
        {of("b0", R"({"type":"nothing"})"), "minecraft:nothing"},
        {of("b1", R"("x:nobody")"), "x:nobody"},
        {of("b2", R"({"type":"ore","size":65,"discard_chance_on_air_exposure":0,"targets":[]})"), "size"},
        {of("b3", R"({"type":"ore","size":3,"discard_chance_on_air_exposure":1.5,"targets":[]})"),
         "discard_chance_on_air_exposure"},
        {of("b4", R"({"type":"sequence","features":[]})"), "List must have contents"},
        {of("b5", R"({"type":"disk","state_provider":{"id":"dirt"},"target":{"type":"true"},"radius":9,"half_height":1})"),
         "radius"},
        {of("b6", R"({"type":"fill_layer","height":4065,"state":{"id":"dirt"}})"), "height"},
        {of("b7", block(R"({"id":"nothing_there"})")), "No block state"},
        {of("b9", R"({"type":"multiface_growth","block":"stone","can_be_placed_on":"stone"})"), "multiface"},
        {of("b10",
            R"({"type":"fossil","fossil_structures":["fossil/spine_1"],"overlay_structures":[],"fossil_processors":[],"overlay_processors":[],"max_empty_corners_allowed":4})"),
         "overlay"},
        {of("b11",
            R"({"type":"block_column","layers":[{"height":-1,"provider":{"id":"dirt"}}],"direction":"up","allowed_placement":{"type":"true"},"prioritize_tip":false})"),
         "height"},
        {of("b12",
            R"({"type":"block_column","layers":[],"direction":"sideways","allowed_placement":{"type":"true"},"prioritize_tip":false})"),
         "sideways"},
        {of("b13", block(R"("x:nobody")")), "x:nobody"},
        {of("b14",
            R"({"type":"replace_single_block","targets":[{"target":{"predicate_type":"nothing"},"state":{"id":"dirt"}}]})"),
         "nothing"},
        {with("c0", R"({"type":"nothing"})"), "nothing"},
        {with("c1", R"({"type":"count","count":5000})"), "count"},
        {with("c2", R"({"type":"rarity_filter","chance":0})"), "chance"},
        {with("c3", R"({"type":"heightmap","heightmap":"THE_TOP"})"), "THE_TOP"},
        {with("c4", R"({"type":"offset","x":17,"y":0,"z":0})"), "x"},
        {with("c5",
              R"({"type":"environment_scan","direction_of_search":"north","target_condition":{"type":"true"},"max_steps":3})"),
         "vertical"},
        {with("c6",
              R"({"type":"environment_scan","direction_of_search":"up","target_condition":{"type":"true"},"max_steps":33})"),
         "max_steps"},
        {with("c7", R"({"type":"block_predicate_filter","predicate":{"type":"matching_blocks","blocks":"nothing_there"}})"),
         "nothing_there"},
        {with("c8",
              R"({"type":"block_predicate_filter","predicate":{"type":"matching_blocks","offset":[17,0,0],"blocks":"dirt"}})"),
         "Position out of range"},
        {with("c9", R"({"type":"height_range","height":{"type":"uniform","min_inclusive":{"absolute":5}}})"), "max_inclusive"},
        {with(
             "c10",
             R"({"type":"height_range","height":{"type":"uniform","min_inclusive":{"absolute":5},"max_inclusive":{"above":5}}})"),
         "max_inclusive"},
        {with("c11", R"({"type":"randomly_selected","placements":[]})"), "placements"},
        {with("c12", R"({"type":"block_predicate_filter","predicate":{"type":"matching_biomes","biomes":"x:nowhere"}})"),
         "x:nowhere"},
        // (Vanilla takes it, and ends in an exception at the first draw: "Bound must be positive".)
        {put_at(
             "bad_draw",
             R"({"type":"disk","state_provider":{"id":"dirt"},"target":{"type":"true"},"radius":{"type":"clamped","source":{"type":"uniform","min_inclusive":-2147483648,"max_inclusive":2147483647},"min_inclusive":0,"max_inclusive":3},"half_height":1})"),
         "No number can be drawn of it"},
        // ---- circles: vanilla reads them, and never comes back from the first chunk that has one
        {R"(x/worldgen/feature/itself.json={"type":"sequence","features":[{"feature":"x:itself","placement":[]}]})",
         "made of itself"},
        {R"(x/worldgen/placed_feature/ring.json={"feature":{"type":"sequence","features":["x:ring"]},"placement":[]})",
         "made of itself"},
        {"x/worldgen/placed_feature/broken.json={\"feature\":", ""},
        {"x/worldgen/placed_feature/list.json=[]", ""},
    };
    Strings files;
    for (const Bad& b : bad) files.push_back(b.file);
    // Three who name what is wrong: nothing is said of them.
    files.push_back(put_at("names_bad", R"({"type":"sequence","features":["x:b0","x:good"]})"));
    files.push_back(put_at("names_a_ring", R"({"type":"sequence","features":["x:good","x:ring"]})"));
    files.push_back(put_at("good", kStone));
    put("a", files);
    read({"a"});
    for (const Bad& b : bad) {
        const usize from = b.file.rfind('/', b.file.find('=')) + 1;
        const std::string id = "x:" + b.file.substr(from, b.file.find(".json=") - from);
        const std::string said = why(id);
        EXPECT_NE(said, "") << id;
        EXPECT_NE(said.find(b.says), std::string::npos) << id << " says: " << said;
    }
    EXPECT_EQ(wrong.size(), bad.size());
    for (const Problems::Wrong& w : wrong) EXPECT_EQ(std::ranges::count(wrong, w.id, &Problems::Wrong::id), 1) << w.id;
    ASSERT_TRUE(there);
    for (const std::string_view name : {"x:names_bad", "x:names_a_ring"}) {
        Ground ground;
        EXPECT_EQ(ground.place(placed(name)).size(), 1u) << name;
    }
    Ground ground;
    EXPECT_TRUE(ground.place(placed("x:b0")).empty());
}

// What would take vanilla a week, or end it: here it is stopped, and what stands by then stays. Nothing is written past the
// chunks that may be written to, and the next feature has its own share again.
TEST_F(PackPlaced, WhatComesToNoEndIsStopped) {
    const std::string far = "2147483647", all = R"({"type":"count","count":4096})";
    std::string nested = kStone;
    for (int i = 0; i < 40; ++i)
        nested = R"({"type":"sequence","features":[{"feature":)" + nested + R"(,"placement":[)" + all +
                 "]},{\"feature\":" + kStone + ",\"placement\":[]}]}";
    const std::string tree_ends =
        R"("dirt_provider":{"id":"dirt"},"ignore_vines":true,"foliage_provider":{"id":"oak_leaves"},"trunk_provider":{"id":"oak_log"},"decorators":[],)";
    put("a",
        {put_at("many", kStone, all + "," + all + "," + all), put_at("deep", nested),
         put_at("column",
                R"({"type":"block_column","layers":[{"height":)" + far + R"(,"provider":{"id":"dirt"}},{"height":)" + far +
                    R"(,"provider":{"id":"dirt"}}],"direction":"up","allowed_placement":{"type":"true"},"prioritize_tip":true})"),
         put_at(
             "mushroom",
             R"({"type":"huge_brown_mushroom","cap_provider":{"id":"brown_mushroom_block"},"stem_provider":{"id":"mushroom_stem"},"can_place_on":{"type":"true"},"foliage_radius":)" +
                 far + "}"),
         put_at(
             "patch",
             R"({"type":"vegetation_patch","replaceable":"#base_stone_overworld","ground_state":{"id":"clay"},"vegetation_feature":{"feature":)" +
                 kStone +
                 R"(,"placement":[]},"surface":"floor","depth":128,"extra_bottom_block_chance":1,"vertical_range":256,"vegetation_chance":1,"xz_radius":1000000,"extra_edge_column_chance":1})"),
         put_at("spikes", R"({"type":"end_spike","crystal_invulnerable":false,"spikes":[{"centerX":0,"centerZ":0,"radius":)" +
                              far + R"(,"height":)" + far + "}]}"),
         put_at("small", kStone)});
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].id << ": " << wrong[0].what;
    for (const std::string_view name : {"x:many", "x:deep", "x:column", "x:mushroom", "x:patch", "x:spikes"}) {
        Ground ground;
        const u64 stopped = ground.region->counts().stopped;
        const Ground::Set set = ground.place(placed(name));
        EXPECT_TRUE(ground.spent) << name << ": " << set.size();
        EXPECT_EQ(ground.region->counts().stopped, stopped + 1) << name;
        for (const auto& [at, state] : set) ASSERT_TRUE(at[0] >= -16 && at[0] < 32 && at[2] >= -16 && at[2] < 32) << name;
        EXPECT_EQ(ground.place(placed("x:small"), 1, {5, 100, 5}).size(), 1u) << "after " << name;
    }
}

// A pack that says one of the jar's anew: it has the row it always had, so that whoever pointed there - a biome, a sapling, the
// code - has the new one; and what is taken away by a filter is nobody's name, while those who point there keep it.
TEST_F(PackPlaced, OneOfTheJarsKeepsItsRow) {
    const u32 row = placed("minecraft:oak");
    const u32 feature = std::ranges::find(ft::kNamedFeatures, "minecraft:oak", &ft::NamedFeature::name)->feature;
    put("a", {R"(minecraft/worldgen/feature/oak.json={"type":"simple_block","to_place":{"id":"clay"}})",
              put_at("mine", R"("minecraft:oak")")});
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].what;
    EXPECT_EQ(placed("minecraft:oak"), row);
    EXPECT_EQ(std::ranges::find(ft::kNamedFeatures, "minecraft:oak", &ft::NamedFeature::name)->feature, feature);
    EXPECT_EQ(std::size(ft::kPlacedNames), std::size(ft::kPlaced));
    const BlockState clay = first_of("minecraft:clay");
    const Ground::Set one{{{4, kFloor, 4}, clay}};
    for (const u32 of : {row, placed("x:mine")}) {
        Ground ground;
        EXPECT_EQ(ground.place(of), one);
    }
    // Without the pack it is the jar's again.
    there.reset();
    Ground ground;
    EXPECT_GT(ground.place(row).size(), 20u);
}

// ...and is another one where a pack says anew what it names, and nothing of the feature itself: the bone of a fossil.
TEST_F(PackPlaced, OneOfTheJarsGoesByAPacksProcessors) {
    const u32 row = placed("minecraft:fossil_upper");
    const auto bones = [&] {
        Ground ground;
        const Ground::Set set = ground.place_feature(ft::kPlaced[row].feature, 1, {4, kFloor, 4});
        return std::ranges::count_if(
            set, [](const auto& at) { return world::block_of(at.second) == world::block_of(blk::kBoneBlock); });
    };
    EXPECT_GT(bones(), 5);
    put("a",
        {R"(minecraft/worldgen/processor_list/fossil_rot.json={"processors":[{"processor_type":"block_rot","integrity":0}]})"});
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].what;
    ASSERT_TRUE(there);
    EXPECT_EQ(bones(), 0);
}

// What the code asks by the name of a tag, and no file says: what a tree grows through, what counts for a heightmap, what a
// carver leaves be, and where a block can stay.
TEST_F(PackPlaced, WhatTheCodeAsksGoesByTheTagsOfPacks) {
    namespace wg = proto::gen::worldgen;
    const BlockState stone = blk::kStone, grass = first_of("minecraft:short_grass");
    const std::vector<u8> heightmaps(std::begin(wg::kHeightmaps), std::end(wg::kHeightmaps));
    const auto sets = [] {
        std::vector<std::string> out;
        for (const ft::TagSet& its : ft::kTagSets)
            out.emplace_back(reinterpret_cast<const char*>(&ft::kStateSets[usize{its.set} * ft::kStateSetBytes]),
                             ft::kStateSetBytes);
        return out;
    };
    const std::vector<std::string> own = sets();
    ASSERT_FALSE(worldgen::in_state_set(ft::kSetTreeGrowsThrough, stone));
    ASSERT_FALSE(heightmaps[grass] & (wg::kOceanFloor | wg::kUncarvable));
    ASSERT_NE(ft::kSurvive[0].op, ft::SurviveOp::kByRule);

    // One tag: all that go by others are made to the bit as the generator has them.
    put("a", {R"(minecraft/tags/block/replaceable_by_trees.json={"values":["stone"]})"});
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].what;
    ASSERT_TRUE(there);
    EXPECT_TRUE(worldgen::in_state_set(ft::kSetTreeGrowsThrough, stone));
    EXPECT_TRUE(std::ranges::equal(heightmaps, std::span<const u8>(std::begin(wg::kHeightmaps), std::end(wg::kHeightmaps))));
    const std::vector<std::string> now = sets();
    for (usize i = 0; i < own.size(); ++i)
        if (ft::kTagSets[i].set != ft::kSetTreeGrowsThrough) {
            EXPECT_EQ(now[i], own[i]) << "the set " << ft::kTagSets[i].set;
        }
    for (u32 row = 0; row < std::size(ft::jar::kSurvive); ++row) EXPECT_EQ(ft::kSurvive[row].op, ft::SurviveOp::kByRule);
    // ...and a feature of the jar's whose file names the tag has it anew.
    there.reset();
    EXPECT_FALSE(worldgen::in_state_set(ft::kSetTreeGrowsThrough, stone));
    EXPECT_NE(ft::kSurvive[0].op, ft::SurviveOp::kByRule);

    put("b", {R"(minecraft/tags/block/blocks_motion_in_heightmap.json={"values":["short_grass"]})",
              R"(minecraft/tags/block/uncarvable.json={"replace":true,"values":["short_grass"]})",
              R"(minecraft/tags/fluid/bubble_column_can_occupy.json={"values":["lava"]})"});
    read({"b"});
    EXPECT_EQ(wg::kHeightmaps[grass], wg::kWorldSurfaceWg | wg::kWorldSurface | wg::kOceanFloorWg | wg::kOceanFloor |
                                          wg::kMotionBlocking | wg::kUncarvable);
    for (u32 s = 0; s < world::state::kCount; ++s) EXPECT_EQ((wg::kHeightmaps[s] & wg::kUncarvable) != 0, s == grass) << s;
    EXPECT_TRUE(worldgen::in_state_set(ft::kSetBubbleColumnIn, blk::kLava));
    EXPECT_FALSE(worldgen::in_state_set(ft::kSetBubbleColumnIn, blk::kLava + 1)) << "that is no source";
}

// What others know of a placed feature: which row an entry of the registry has, by its number (ft::kPlacedOf); what of it bone
// meal may grow by itself (ft::kPlacedMeal) - its feature and those that it is made of, of which a tag has the ones -; and which
// one says the same (ft::kPlacedSame).
TEST_F(PackPlaced, WhatOthersAskOfOne) {
    Strings files = {
        feature("clay", block(R"({"id":"clay"})")), feature("stone", kStone), put_at("good", R"("x:clay")"),
        put_at(
            "one_of",
            R"({"type":"random_selector","features":[{"feature":"x:good","chance":0.5}],"default":)"
            R"({"feature":{"type":"random_boolean_selector","feature_true":"x:good","feature_false":{"feature":"x:stone","placement":[]}},"placement":[]}})"),
        // (What a pillar ends in, or a patch grows, is no feature that it is made of: Feature.getSubFeatures.)
        put_at("cap", R"({"type":"single_block_pillar","block":{"id":"stone"},"direction":"up","cap_feature":"x:good"})"),
        R"(minecraft/tags/worldgen/feature/can_spawn_from_bone_meal.json={"values":["x:clay"]})",
        R"(x/worldgen/placed_feature/a.json={"feature":{"type":"simple_block","to_place":{"id":"dirt"}},"placement":[{"type":"count","count":2}]})",
        R"(x/worldgen/placed_feature/b.json={"placement":[{"count":2.0,"type":"minecraft:count"}],"feature":{"to_place":{"id":"minecraft:dirt"},"type":"simple_block"}})",
        R"(x/worldgen/placed_feature/c.json={"feature":{"type":"simple_block","to_place":{"id":"dirt"}},"placement":[{"type":"count","count":3}]})",
        put_at("twice0", R"("x:clay")")};
    for (int i = 0; i < 30; ++i) {  // twice as many each time
        const std::string half = "\"x:twice" + std::to_string(i) + "\"";
        files.push_back(put_at("twice" + std::to_string(i + 1), R"({"type":"sequence","features":[)" + half + "," + half + "]}"));
    }
    put("a", files);
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].id << ": " << wrong[0].what;
    const reg::Registry& all = *reg::registry_named("worldgen/placed_feature");
    ASSERT_EQ(std::size(ft::kPlacedOf), all.count);
    for (u32 n = 0; n < all.count; ++n) EXPECT_EQ(ft::kPlacedNames[ft::kPlacedOf[n]], all.names[n]) << n;
    const Strings clay{"x:clay"};
    EXPECT_EQ(meals_of(placed("x:good")), clay);
    EXPECT_EQ(meals_of(placed("x:one_of")), (Strings{"x:clay", "x:clay"}));
    EXPECT_EQ(meals_of(placed("x:cap")), Strings{});
    EXPECT_EQ(meals_of(placed("x:twice3")).size(), 8u);
    EXPECT_EQ(meals_of(placed("x:twice30")).size(), 4096u);
    EXPECT_EQ(ft::kPlacedSame[placed("x:b")], placed("x:a")) << "in another order, and the names in full";
    EXPECT_EQ(ft::kPlacedSame[placed("x:a")], placed("x:a"));
    EXPECT_EQ(ft::kPlacedSame[placed("x:c")], placed("x:c"));
    EXPECT_EQ(ft::kPlacedSame[placed("x:twice0")], placed("x:good"));
}

namespace {

// A tree of these leaves, one log's width, with these decorators.
std::string tree_of(const std::string& leaves, const std::string& decorators, bool small = false) {
    return R"({"type":"tree","trunk_provider":{"id":"oak_log"},"foliage_provider":{"id":")" + leaves +
           R"("},"below_trunk_provider":{"id":"dirt"},"ignore_vines":true,"minimum_size":{"type":"two_layers_feature_size"},)"
           R"("trunk_placer":{"type":"straight_trunk_placer","height_rand_a":0,"height_rand_b":0,"base_height":)" +
           (small ? "1" : "5") +
           "},"
           R"("foliage_placer":{"type":"blob_foliage_placer","offset":0,"radius":)" +
           (small ? R"(0,"height":1)" : R"(2,"height":3)") + R"(},"decorators":[)" + decorators + "]}";
}
const std::string kMoss = R"({"type":"pale_moss","leaves_probability":0.0,"trunk_probability":0.0,"ground_probability":1.0})";

}  // namespace

// A feature that places others while it is not done works in lists that those do not touch: a patch on every column of a patch,
// and a tree at the foot of a tree.
TEST_F(PackPlaced, OneWithinAnotherOfItsKind) {
    const auto patch = [](const std::string& ground, const std::string& on_it, int radius) {
        return R"({"type":"vegetation_patch","replaceable":["grass_block","dirt","clay"],"ground_state":{"id":")" + ground +
               R"("},"vegetation_feature":)" + on_it +
               R"(,"surface":"floor","depth":1,"extra_bottom_block_chance":0,"vertical_range":4,"vegetation_chance":1,"xz_radius":)" +
               std::to_string(radius) + R"(,"extra_edge_column_chance":0})";
    };
    const std::string stone = R"({"feature":)" + kStone + R"(,"placement":[]})";
    put("a", {put_at("patches", patch("clay", R"({"feature":)" + patch("sand", stone, 0) + R"(,"placement":[]})", 2)),
              put_at("plain", patch("clay", stone, 2)), put_at("tree", tree_of("birch_leaves", kMoss)),
              put_at("alone", tree_of("birch_leaves", "")),
              "minecraft/worldgen/feature/pale_moss_patch.json=" + tree_of("oak_leaves", "", true)});
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].id << ": " << wrong[0].what;
    Ground ground;
    const auto count = [](const Ground::Set& set, BlockState state) {
        return std::ranges::count_if(set, [&](const auto& s) { return s.second == state; });
    };
    const auto of = [&](const char* name) {
        ground.again();
        return ground.place(placed(name));
    };
    const auto columns = count(of("x:plain"), first_of("minecraft:stone"));
    ASSERT_EQ(columns, 25);
    // Each of its columns becomes clay, and then the sand of the patch that is put on it, with a stone on that.
    const Ground::Set both = of("x:patches");
    EXPECT_EQ(count(both, first_of("minecraft:stone")), columns);
    EXPECT_EQ(count(both, first_of("minecraft:sand")), columns);

    // A tree with another at its foot, which is put up in its own trunk's place: every leaf of the first has the distance from
    // its log that it has when it stands alone.
    const Ground::Set alone = of("x:alone"), two = of("x:tree");
    EXPECT_GT(count(two, first_of("minecraft:oak_log")), 0);
    const u32 birch = world::block_of(first_of("minecraft:birch_leaves"));
    u32 leaves = 0;
    for (const auto& [at, state] : alone)
        if (world::block_of(state) == birch) {
            const auto its = two.find(at);
            ASSERT_NE(its, two.end());
            if (world::block_of(its->second) != birch) continue;  // (the other tree has put its log or its leaf there)
            ++leaves;
            EXPECT_LE(worldgen::prop::get(its->second, worldgen::prop::Prop::kDistance),
                      worldgen::prop::get(state, worldgen::prop::Prop::kDistance))
                << at[0] << " " << at[1] << " " << at[2];
        }
    EXPECT_GT(leaves, 10u);
}

// ...and one that comes back to itself is a mistake, whichever way: through what the code of a decorator names, and through a tag
// alone.
TEST_F(PackPlaced, ACircleIsAMistakeWhicheverWayItGoes) {
    put("a",
        {"minecraft/worldgen/feature/pale_moss_patch.json=" + tree_of("oak_leaves", kMoss),
         R"(x/worldgen/placed_feature/one.json={"feature":{"type":"sequence","features":"#x:ring"},"placement":[]})",
         R"(x/tags/worldgen/placed_feature/ring.json={"values":["x:one"]})", put_at("tree", tree_of("birch_leaves", kMoss))});
    read({"a"});
    EXPECT_NE(why("minecraft:pale_moss_patch").find("is made of itself"), std::string::npos) << why("minecraft:pale_moss_patch");
    EXPECT_NE(why("x:one").find("is made of itself"), std::string::npos) << why("x:one");
    EXPECT_EQ(why("x:tree"), "") << "it is said of the one that is wrong";
}

// A tag may hold any block. What the jar asks a tag about is asked of what has it, and what it asks a class about goes by no tag.
TEST_F(PackPlaced, ATagMayHoldABlockThatItIsNotMadeFor) {
    const BlockState stone = blk::kStone, slab = first_of("minecraft:oak_slab");
    put("a", {R"(minecraft/tags/block/speleothems.json={"values":["stone"]})",
              R"(minecraft/tags/block/campfires.json={"values":["oak_slab"]})",
              R"(minecraft/tags/block/candles.json={"values":["oak_slab"]})",
              R"(minecraft/tags/block/trapdoors.json={"values":["stone"]})"});
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].what;
    ASSERT_TRUE(there);
    ASSERT_TRUE(worldgen::in_state_set(ft::kSetSpeleothems, stone));
    EXPECT_FALSE(worldgen::speleothem_pointing(stone, world::kUp) || worldgen::speleothem_pointing(stone, world::kDown));
    EXPECT_FALSE(worldgen::in_state_set(ft::kSetCampfires, slab) || worldgen::in_state_set(ft::kSetCandles, slab));
    EXPECT_FALSE(worldgen::in_state_set(ft::kSetTrapdoors, stone));
    // A property that a block has not: no division by its stride.
    EXPECT_EQ(worldgen::prop::get(stone, worldgen::prop::Prop::kVerticalDirection), 0u);
    EXPECT_FALSE(worldgen::prop::flag(stone, worldgen::prop::Prop::kLit));
}

// Numbers that stand the other way round, or below nought, where the jar takes them so.
TEST_F(PackPlaced, NumbersAsTheJarTakesThem) {
    const auto geode = [](int from, int to) {
        return R"({"type":"geode","blocks":{"filling_provider":{"id":"air"},"inner_layer_provider":{"id":"amethyst_block"},)"
               R"("alternate_inner_layer_provider":{"id":"budding_amethyst"},"middle_layer_provider":{"id":"calcite"},)"
               R"("outer_layer_provider":{"id":"smooth_basalt"},"inner_placements":[{"id":"small_amethyst_bud"}],)"
               R"("cannot_replace":[],"invalid_blocks":[]},"layers":{},"crack":{},"invalid_blocks_threshold":1,)"
               R"("min_gen_offset":)" +
               std::to_string(from) + R"(,"max_gen_offset":)" + std::to_string(to) + "}";
    };
    const auto spikes = [](int radius) {
        return R"({"type":"end_spike","crystal_invulnerable":false,"spikes":[{"centerX":4,"centerZ":4,"height":80,"radius":)" +
               std::to_string(radius) + "}]}";
    };
    const auto height = [](int plateau) {
        return R"({"type":"height_range","height":{"type":"trapezoid","min_inclusive":{"absolute":100},"max_inclusive":)"
               R"({"absolute":140},"plateau":)" +
               std::to_string(plateau) + "}}";
    };
    put("a", {put_at("geode", geode(-16, 16)), put_at("geode_back", geode(16, -16)), put_at("spike", spikes(3)),
              put_at("spike_back", spikes(-3)), put_at("wide", kStone, height(-10)), put_at("no_end", kStone, height(-100))});
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].id << ": " << wrong[0].what;
    Ground ground;
    const auto of = [&](const char* name, i64 seed = 1) {
        ground.again();
        return ground.place(placed(name), seed, {4, 0, 4});
    };
    const Ground::Set geode_as_it_is = of("x:geode");
    EXPECT_GT(geode_as_it_is.size(), 100u);
    EXPECT_EQ(of("x:geode_back"), geode_as_it_is);
    const Ground::Set spike = of("x:spike");
    EXPECT_GT(spike.size(), 1000u);
    EXPECT_EQ(of("x:spike_back"), spike);
    // TrapezoidHeight.sample: plateauStart 25, plateauEnd 15 of 40: a number up to 15 and one up to 25.
    i32 least = 1000, most = 0;
    for (i64 seed = 0; seed < 400; ++seed) {
        const Ground::Set one = of("x:wide", seed);
        ASSERT_EQ(one.size(), 1u);
        least = std::min(least, one.begin()->first[1]), most = std::max(most, one.begin()->first[1]);
    }
    EXPECT_TRUE(least >= 100 && least < 104 && most <= 140 && most > 136) << least << " " << most;
    EXPECT_EQ(of("x:no_end").size(), 1u);  // (there vanilla throws)
}

// One of the jar's that a filter took is nobody's: who asks for it by its name - a sapling - is told so, and none comes of it.
TEST_F(PackPlaced, OneThatAFilterTookIsNotThere) {
    const auto row_of = [] {
        for (const ft::NamedFeature& f : ft::jar::kNamedFeatures)
            if (f.name == "minecraft:pale_oak_bonemeal") return f.feature;
        return u16{0};
    };
    const u16 row = row_of();
    ASSERT_EQ(ft::kFeatures[row].type, ft::FeatureType::kTree);
    put("a", {put_at("one", kStone)}, "worldgen/feature/pale_oak_bonemeal.json");
    read({"a"});
    ASSERT_TRUE(there);
    EXPECT_EQ(ft::kFeatures[row].type, ft::FeatureType::kUnported);
    Ground ground;
    EXPECT_EQ(ground.place_feature(row, 1, {4, kFloor, 4}), Ground::Set{});
    EXPECT_FALSE(ground.placed_something);
}

// What each costs is what it does (Region::pay): as many of the dearest there are as a file may ask for come to an end, long
// before all are placed - and one that is ended takes nothing from those behind it but what it has cost.
TEST_F(PackPlaced, WhatIsDearIsPaidFor) {
    const std::string all = R"({"type":"count","count":4096})";
    Strings files, names;
    const auto often = [&](const char* name, const std::string& feature) {
        files.push_back(put_at(name, feature, all + "," + all + "," + all)), names.push_back(std::string("x:") + name);
    };
    often("iceberg", R"({"type":"iceberg","state":{"id":"packed_ice"}})");
    often("lake", R"({"type":"lake","fluid":{"id":"water"},"barrier":{"id":"stone"},"can_place_feature":{"type":"true"},)"
                  R"("can_replace_with_air_or_fluid":{"type":"true"},"can_replace_with_barrier":{"type":"true"}})");
    often("blobs", R"({"type":"netherrack_replace_blobs","target":{"id":"stone"},"state":{"id":"clay"},"radius":12})");
    often("top", R"({"type":"freeze_top_layer"})");
    often("delta", R"({"type":"delta_feature","contents":{"id":"lava"},"rim":{"id":"stone"},"size":16,"rim_size":2})");
    often("island", R"({"type":"end_island"})");
    often(
        "fungus",
        R"({"type":"huge_fungus","valid_base_block":{"id":"grass_block"},"stem_state":{"id":"stone"},"hat_state":{"id":"clay"},)"
        R"("decor_state":{"id":"glowstone"},"replaceable_blocks":{"type":"true"}})");
    files.push_back(put_at("small", kStone));
    files.push_back(put_at("asks", kStone, R"({"type":"biome"})"));
    put("a", files);
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].id << ": " << wrong[0].what;
    Ground ground;
    for (const std::string& name : names) {
        ground.again();
        const auto from = std::chrono::steady_clock::now();
        ground.place(placed(name));
        EXPECT_TRUE(ground.spent) << name;
        // (No test of a clock: said for who changes what one pays.)
        if (std::getenv("FEATURE_COST"))
            std::fprintf(stderr, "COST a whole share of %s: %.0f ms\n", name.c_str(),
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
    }
    ground.again();
    worldgen::Region& region = *ground.region;
    const i64 before = region.left();
    for (u32 i = 0; i < 100; ++i) {
        ground.place(placed("x:asks"));  // ("Tried to biome check an unregistered feature")
        EXPECT_TRUE(ground.spent);
    }
    EXPECT_GT(region.left(), before - 100'000);
    EXPECT_EQ(ground.place(placed("x:small")).size(), 1u);
}

// What a sapling, bone meal or `/place feature` may take while everybody waits (Region::kLiveWork) is enough for each of the
// jar's, with what a level does for every block that is set.
TEST(PlacedInALevel, EachOfTheJarsIsDone) {
    Ground ground;
    i64 dearest = 0;
    std::string which;
    for (const ft::NamedFeature& f : ft::jar::kNamedFeatures)
        for (const i32 y : {kFloor, 30, 2}) {
            ground.again();
            ground.region->allow(worldgen::Region::kLiveWork);
            ground.region->set_costs(worldgen::Region::kLiveSet);
            ground.place_feature(f.feature, y, {4, y, 4});
            EXPECT_FALSE(ground.spent) << f.name << " at " << y;
            const i64 took = worldgen::Region::kLiveWork - ground.region->left();
            if (took > dearest) dearest = took, which = f.name;
        }
    EXPECT_LT(dearest, worldgen::Region::kLiveWork / 2) << which;
    if (std::getenv("FEATURE_COST"))
        std::fprintf(stderr, "COST in a level: %s, %lld\n", which.c_str(), static_cast<long long>(dearest));
}

// A template of a pack's, read when it is first placed: turned as its entry says, through what processors the feature has. One
// that nobody has a file of is of nothing; and one that is placed without end is stopped as all else.
TEST_F(PackPlaced, ATemplateOfAPack) {
    worldgen::LooseTemplate two;
    two.size = {2, 1, 1};
    two.palettes.push_back({{{0, 0, 0}, static_cast<u16>(blk::kGoldBlock), -1}, {{1, 0, 0}, static_cast<u16>(blk::kStone), -1}});
    base::ByteBuf raw;
    server::write_template(two, raw);
    std::vector<u8> file;
    world::deflate_gzip({raw.data, raw.len}, file);
    const auto placing = [](const std::string& id, const std::string& more = {}) {
        return R"({"type":"template","templates":[{"weight":1,"data":{"id":")" + id + R"("}}])" + more + "}";
    };
    const std::string
        north = R"({"type":"template","templates":[{"weight":1,"data":{"id":"x:two","rotations":["none"]}}])",
        dirt =
            R"(,"processors":[{"processor_type":"rule","rules":[{"input_predicate":{"predicate_type":"block_match","block":"stone"},"location_predicate":{"predicate_type":"always_true"},"output_state":"dirt"}]}]})",
        all = R"({"type":"count","count":4096})";
    put("a", {"x/structure/two.nbt=" + std::string(file.begin(), file.end()), put_at("plain", north + "}"),
              put_at("changed", north + dirt), put_at("any", placing("x:two")), put_at("none", placing("x:nobody")),
              put_at("igloo", placing("igloo/top")), put_at("often", placing("x:two"), all + "," + all)});
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].id << ": " << wrong[0].what;
    Ground ground;
    const auto at = [&](const char* name) {
        ground.again();
        return ground.place(placed(name));
    };
    using Set = Ground::Set;
    const auto gold = static_cast<BlockState>(blk::kGoldBlock), stone = static_cast<BlockState>(blk::kStone),
               its_dirt = static_cast<BlockState>(blk::kDirt);
    EXPECT_EQ(at("x:plain"), (Set{{{3, kFloor, 4}, gold}, {{4, kFloor, 4}, stone}}));
    EXPECT_EQ(at("x:changed"), (Set{{{3, kFloor, 4}, gold}, {{4, kFloor, 4}, its_dirt}}));
    EXPECT_EQ(at("x:any").size(), 2u);
    EXPECT_GT(at("x:igloo").size(), 50u);
    EXPECT_EQ(at("x:none"), Set{});
    EXPECT_FALSE(ground.placed_something || ground.spent);
    at("x:often");
    EXPECT_TRUE(ground.spent);
}

// A rule that goes by the distance measures it from where the template is placed (placeInWorld's second place): of a pillar the
// foot alone is changed, wherever it stands.
TEST_F(PackPlaced, ADistanceIsFromWhereItIsPlaced) {
    worldgen::LooseTemplate pillar;
    pillar.size = {1, 3, 1};
    pillar.palettes.emplace_back();
    for (i32 y = 0; y < 3; ++y) pillar.palettes[0].push_back({{0, y, 0}, static_cast<u16>(blk::kDiamondBlock), -1});
    base::ByteBuf raw;
    server::write_template(pillar, raw);
    std::vector<u8> file;
    world::deflate_gzip({raw.data, raw.len}, file);
    const std::string foot =
        R"([{"processor_type":"rule","rules":[{"input_predicate":{"predicate_type":"block_match","block":"diamond_block"},)"
        R"("location_predicate":{"predicate_type":"always_true"},"position_predicate":{"predicate_type":"axis_aligned_linear_pos",)"
        R"("axis":"y","min_dist":0,"max_dist":1,"min_chance":1,"max_chance":0},"output_state":"gold_block"}]}])";
    put("a", {"x/structure/pillar.nbt=" + std::string(file.begin(), file.end()),
              put_at("template",
                     R"({"type":"template","templates":[{"weight":1,"data":{"id":"x:pillar"}}],"processors":)" + foot + "}"),
              put_at("fossil", R"({"type":"fossil","fossil_structures":["x:pillar"],"overlay_structures":["x:nobody"],)"
                               R"("fossil_processors":)" +
                                   foot + R"(,"overlay_processors":[],"max_empty_corners_allowed":7})")});
    read({"a"});
    ASSERT_EQ(wrong.size(), 0u) << wrong[0].id << ": " << wrong[0].what;
    Ground ground;
    for (const char* name : {"x:template", "x:fossil"}) {
        ground.again();
        const Ground::Set set = ground.place(placed(name));
        ASSERT_EQ(set.size(), 3u) << name;
        const i32 low = set.begin()->first[1];
        for (const auto& [at, state] : set)
            EXPECT_EQ(world::block_of(state), world::block_of(at[1] == low ? blk::kGoldBlock : blk::kDiamondBlock))
                << name << at[1];
    }
}

// A pack that has nothing of these kinds costs nothing: no row is made anew.
TEST_F(PackPlaced, WhatNoPackTouchesIsNotMade) {
    put("a", {"x/jukebox_song/a.json={}"});
    read({"a"});
    EXPECT_FALSE(there);
    EXPECT_EQ(std::size(ft::kPlaced), std::size(ft::jar::kPlaced));
}

}  // namespace server::packs
