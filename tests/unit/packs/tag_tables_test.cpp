// SPDX-License-Identifier: GPL-3.0-or-later
// The bits of the program's tables that a tag has a part in (server/packs/tag_tables.*), against the tags they are made of.
#include "server/packs/tag_tables.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <type_traits>
#include <vector>

#include "entity/variant_choice.hpp"
#include "proto/frame.hpp"
#include "proto/gen/current.hpp"
#include "proto/registries.hpp"
#include "proto/tags.hpp"
#include "server/packs/library.hpp"
#include "server/packs/of_the_start.hpp"
#include "server/packs/standstill.hpp"
#include "world/block.hpp"
#include "world/chunk.hpp"
#include "world/dimension.hpp"
#include "world/generator.hpp"

#include PROTO_GEN_COMBAT_HPP
#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_MINING_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace {

namespace gen = proto::gen;
namespace blk = proto::gen::block;
namespace path = proto::gen::path;
namespace physics = proto::gen::physics;
namespace tag = proto::gen::tag;
using namespace server::packs;
using proto::Tags;
using Names = std::vector<std::string>;
using world::BlockState;

constexpr std::string_view kBlock = "minecraft:block", kItem = "minecraft:item", kEntity = "minecraft:entity_type";

// The jar's tags, but for what `change` does to them.
std::shared_ptr<const Tags> changed(const std::function<void(std::vector<Tags::Registry>&)>& change) {
    std::vector<Tags::Registry> all = Tags::of_the_jar().all();
    change(all);
    return std::make_shared<const Tags>(std::move(all));
}
std::vector<Tags::Tag>& of(std::vector<Tags::Registry>& all, std::string_view registry) {
    return std::ranges::find(all, registry, &Tags::Registry::key)->tags;
}
Tags::Tag& one(std::vector<Tags::Registry>& all, std::string_view registry, std::string_view name) {
    return *std::ranges::find(of(all, registry), name, &Tags::Tag::name);
}
u32 block(u32 state) { return world::block_of(static_cast<BlockState>(state)); }

// The tables as they are with these tags, for as long as this is there.
struct With {
    std::shared_ptr<const base::LiveRows> rows;
    base::LiveTables tables;
    explicit With(const std::shared_ptr<const Tags>& tags) : rows(tables_of(tags.get(), nullptr)) {
        if (rows) tables.apply(rows->patches());
    }
};

u32 path_type(u32 state) { return path::kState[state] & path::kTypeMask; }

}  // namespace

// The generator and tag_tables.cpp make one thing of the jar's tags: of every bit that is a tag's, every set, every copy.
TEST(PackTagTables, OfTheJarsTagsAreTheProgramsTables) {
    EXPECT_EQ(not_as(Tags::of_the_jar()), Names{});
    EXPECT_EQ(tables_of(nullptr, nullptr), nullptr);
    // ...and a pack that says the same changes nothing.
    EXPECT_EQ(tables_of(changed([](auto&) {}).get(), nullptr), nullptr);
}

// Whoever asks may have nothing: no item in its hand, no block, no type (0xFFFFFFFF). That is in no set, and so is what lies
// behind the last entry of the registry - of each of the eight there are.
TEST(PackTagTables, WhatIsNoEntryIsInNoSet) {
    const auto none = []<class Set>(std::type_identity<Set>, u32 sets, u32 entries, const char* registry) {
        for (u32 row = 0; row < sets; ++row)
            for (const u32 id :
                 {entries, entries + 1, entries + 63, entries + 64, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFC0u, 0xFFFFFFFFu}) {
                EXPECT_FALSE(tag::has(Set{static_cast<unsigned short>(row)}, id)) << registry << ", set " << row << ": " << id;
                EXPECT_FALSE(base::among(Set{static_cast<unsigned short>(row)}, id)) << registry << ", set " << row << ": " << id;
            }
    };
    none(std::type_identity<tag::Block>(), tag::block::kCount, tag::block::kEntries, "block");
    none(std::type_identity<tag::Item>(), tag::item::kCount, tag::item::kEntries, "item");
    none(std::type_identity<tag::EntityType>(), tag::entity_type::kCount, tag::entity_type::kEntries, "entity_type");
    none(std::type_identity<tag::Fluid>(), tag::fluid::kCount, tag::fluid::kEntries, "fluid");
    none(std::type_identity<tag::PoiType>(), tag::point_of_interest_type::kCount, tag::point_of_interest_type::kEntries, "poi");
    none(std::type_identity<tag::Biome>(), tag::biome::kCount, tag::biome::kRows.entries, "biome");
    none(std::type_identity<tag::Structure>(), tag::structure::kCount, tag::structure::kRows.entries, "structure");
    none(std::type_identity<tag::Enchantment>(), tag::enchantment::kCount, tag::enchantment::kRows.entries, "enchantment");
    // The numbers are the registries': the last entry of each may be asked for.
    EXPECT_EQ(tag::item::kEntries, world::item_count());
    EXPECT_EQ(tag::block::kEntries, world::state::kBlockCount);
    EXPECT_EQ(tag::entity_type::kEntries, gen::entity_type::kCount);
    // ...and so of what a mob eats, be it a tag, one item or nothing.
    for (const gen::mobs::Mob& mob : gen::mobs::kMobs) EXPECT_FALSE(gen::mobs::wants(mob.food, 0xFFFFFFFFu));
    EXPECT_FALSE(gen::mobs::wants(gen::mobs::kNoItems, 0xFFFFFFFFu));
}

TEST(PackTagTables, OfOtherTagsAreAnother) {
    const auto tags = changed([](std::vector<Tags::Registry>& all) {
        one(all, kBlock, "minecraft:climbable").members.push_back(block(blk::kDirt));
        one(all, kBlock, "minecraft:fences").members.clear();
        std::erase(one(all, kBlock, "minecraft:mineable/shovel").members, block(blk::kDirt));
        one(all, kBlock, "minecraft:wither_immune").members.push_back(block(blk::kDirt));
        one(all, kItem, "minecraft:cow_food").members = {gen::item::kStick};
        std::erase_if(of(all, kEntity), [](const Tags::Tag& t) { return t.name == "minecraft:undead"; });
        one(all, "minecraft:damage_type", "minecraft:is_fall").members.clear();
        one(all, "minecraft:worldgen/biome", "minecraft:without_zombie_sieges").members = {0};
    });
    const u32 fence = path_type(blk::kOakFence);
    const gen::mobs::Items cows = gen::mobs::kMobs[gen::mobs::kMobOf[gen::entity_type::kCow]].food;
    const auto holds = [&](bool jars) {
        EXPECT_EQ((physics::kTagged[blk::kDirt] & physics::kClimbable) != 0, !jars);
        EXPECT_TRUE(physics::kTagged[blk::kLadder] & physics::kClimbable);
        EXPECT_EQ((physics::kTagged[blk::kOakFence] & physics::kFence) != 0, jars);
        EXPECT_EQ(path_type(blk::kOakFence), jars ? fence : u32{path::kBlocked});
        EXPECT_EQ(path_type(blk::kOakFenceGate), fence);  // (that one is by its class)
        EXPECT_EQ(world::is(static_cast<BlockState>(blk::kDirt), gen::attached::kWitherImmune), !jars);
        EXPECT_EQ(gen::mobs::wants(cows, gen::item::kStick), !jars);
        EXPECT_EQ(gen::mobs::wants(cows, gen::item::kWheat), jars);
        EXPECT_EQ(tag::has(gen::spawning::kWithoutSieges, 0), !jars);
        EXPECT_EQ((gen::damage::kTypes[gen::damage::kFall].tags & gen::damage::kTagIsFall) != 0, jars);
    };
    holds(true);
    {
        const With with(tags);
        ASSERT_TRUE(with.rows);
        EXPECT_EQ(not_as(*tags), Names{});
        EXPECT_FALSE(not_as(Tags::of_the_jar()).empty());
        holds(false);
    }
    holds(true);
    EXPECT_EQ(not_as(Tags::of_the_jar()), Names{});
}

// Whatever is changed of all tags: what is made of them is what they say, from the jar's tables as from another library's, and
// with those gone everything is as it was.
TEST(PackTagTables, WhateverTheTagsHoldIsWhatTheTablesSay) {
    std::mt19937 draw(5);
    const auto shuffled = [&] {
        return changed([&](std::vector<Tags::Registry>& all) {
            for (Tags::Registry& r : all) {
                u32 most = 0;
                for (const Tags::Tag& t : r.tags)
                    for (const u32 m : t.members) most = std::max(most, m);
                std::erase_if(r.tags, [&](const Tags::Tag&) { return draw() % 16 == 0; });
                for (Tags::Tag& t : r.tags) {
                    std::erase_if(t.members, [&](u32) { return draw() % 8 == 0; });
                    for (u32 n = draw() % 4; n > 0; --n)
                        if (const u32 m = draw() % (most + 1); std::ranges::find(t.members, m) == t.members.end())
                            t.members.push_back(m);
                }
            }
        });
    };
    std::vector<u8> state_flags(std::begin(world::state::kFlags), std::end(world::state::kFlags));
    for (u32 round = 0; round < 4; ++round) {
        const auto first = shuffled(), second = shuffled();
        Library last;
        last.tags = first;
        const With with(first);
        last.tables = with.rows;
        EXPECT_EQ(not_as(*first), Names{});
        EXPECT_EQ(tables_of(first.get(), &last), with.rows);
        // The next library is made while the last one is in force, and put in its place.
        const std::shared_ptr<const base::LiveRows> next = tables_of(second.get(), &last);
        ASSERT_TRUE(next);
        {
            base::LiveTables& in_force = const_cast<base::LiveTables&>(with.tables);
            in_force.undo();
            in_force.apply(next->patches());
        }
        EXPECT_EQ(not_as(*second), Names{});
    }
    EXPECT_EQ(not_as(Tags::of_the_jar()), Names{});
    EXPECT_TRUE(std::ranges::equal(state_flags, world::state::kFlags));
}

// What is read once and names a tag asks it, all of what stands in these tables does ("state.is(infiniburn)": HolderSet.contains,
// which is `holder.is(key)`): what the tag held before it went is nothing to them.
TEST(PackTagTables, ATagThatIsGoneHasNobodyInIt) {
    const Tags::Registry blocks{std::string(kBlock), {{"minecraft:infiniburn_nether", {block(blk::kStone)}}}};
    std::vector<Tags::Registry> all = Tags::of_the_jar().all();
    std::erase_if(of(all, kBlock), [](const Tags::Tag& t) { return t.name == "minecraft:infiniburn_nether"; });
    const auto bare = std::make_shared<const Tags>(all), held = std::make_shared<const Tags>(all, std::vector{blocks});
    EXPECT_EQ(held->find(kBlock, "minecraft:infiniburn_nether"), nullptr);
    ASSERT_TRUE(held->find(kBlock, "minecraft:infiniburn_nether", Tags::Use::kWalked));
    const auto with_none = tables_of(bare.get(), nullptr), with_stone = tables_of(held.get(), nullptr);
    ASSERT_TRUE(with_none && with_stone);
    EXPECT_NE(with_none->patches().size(), 0u);
    EXPECT_EQ(with_stone->patches().size(), with_none->patches().size());
    const With with(held);
    EXPECT_EQ(not_as(*bare), Names{});  // (the same as if nothing had ever been in it)
}

// An enchantment of a pack's that goes on what a tag of a pack's holds names a set of its own (read/enchantments.cpp), which has
// what the tag has now; where that is gone, nothing (Enchantment.canEnchant: supportedItems.contains).
TEST(PackTagTables, ASetOfAPacksOwnTagHasWhatTheTagHas) {
    namespace loot = gen::loot;
    static constexpr loot::ItemSet kSets[] = {{0, 1}, {1, 2}};
    static constexpr unsigned short kItems[] = {gen::item::kStick, gen::item::kStick, gen::item::kBone};
    struct Start {
        OfTheStart was = of_the_start();
        ~Start() { set_of_the_start(std::move(was)); }
    } const before;
    const auto tools = [](std::vector<u32> items) {
        return changed([&](std::vector<Tags::Registry>& all) { of(all, kItem).push_back({"x:tools", items}); });
    };
    OfTheStart start;
    start.tags = tools({gen::item::kStick});
    start.sets = {{0, std::string(kItem), "x:tools"}};
    start.item_sets = kSets, start.set_items = kItems;
    set_of_the_start(start);
    const auto has = [](u32 set) {
        const loot::ItemSet& its = loot::kItemSets[set];
        return std::vector<u32>(loot::kSetItems.data() + its.first, loot::kSetItems.data() + its.first + its.n);
    };
    {
        const With with(tools({gen::item::kWheat, gen::item::kBone}));
        std::vector<u32> want{gen::item::kWheat, gen::item::kBone};
        std::ranges::sort(want);  // (it is searched)
        ASSERT_EQ(loot::kItemSets.size(), 2u);
        EXPECT_EQ(has(0), want);
        EXPECT_EQ(has(1), (std::vector<u32>{gen::item::kStick, gen::item::kBone}));  // (no tag's: it stays)
    }
    // As it was when the server started: there is nothing to change.
    EXPECT_EQ(tables_of(start.tags.get(), nullptr), nullptr);
    std::vector<Tags::Registry> all = Tags::of_the_jar().all();
    const std::vector<Tags::Registry> gone{{std::string(kItem), {{"x:tools", {gen::item::kStick}}}}};
    const With with(std::make_shared<const Tags>(all, gone));
    ASSERT_EQ(loot::kItemSets.size(), 2u);
    EXPECT_EQ(has(0), std::vector<u32>{});
    EXPECT_EQ(has(1), (std::vector<u32>{gen::item::kStick, gen::item::kBone}));
}

// A chunk that was read before a reload has what it keeps of its blocks by the tables of before: it is made again where one of
// its states has become another, and only there.
TEST(PackTagTables, AChunkThatIsThereFollows) {
    const auto of_stone = [](BlockState state) {
        auto c = std::make_unique<world::Chunk>();
        c->sections_count = 1;
        c->sections[0].single = state;  // (the whole section is that)
        c->facts_by = world::state_tables.number;
        world::fill_section_masks(*c);
        world::count_random_ticks(*c);
        return c;
    };
    const auto stone = of_stone(static_cast<BlockState>(blk::kStone)), dirt = of_stone(static_cast<BlockState>(blk::kDirt));
    EXPECT_EQ(stone->fall_sections, 0u);
    const auto tags = changed([](std::vector<Tags::Registry>& all) {
        one(all, kBlock, "minecraft:fall_damage_resetting").members.push_back(block(blk::kStone));
    });
    const auto put = [](const std::shared_ptr<const base::LiveRows>& rows, InForce& tables) { tables.put(rows); };
    InForce tables;
    put(tables_of(tags.get(), nullptr), tables);
    EXPECT_TRUE(world::renew_facts(*stone));
    EXPECT_FALSE(world::renew_facts(*dirt));
    EXPECT_EQ(stone->fall_sections, 1u);
    EXPECT_FALSE(world::renew_facts(*stone));
    put(nullptr, tables);
    EXPECT_TRUE(world::renew_facts(*stone));
    EXPECT_EQ(stone->fall_sections, 0u);
    EXPECT_FALSE(world::renew_facts(*dirt));
}

// What is read once and becomes rows names tags as well: which biomes give a cow its coat, what is a sulfur cube of which kind,
// which pictures are hung.
TEST(PackTagTables, WhatIsReadOnceGoesByThem) {
    namespace cube = gen::mobs::sulfur_cube;
    namespace painting = gen::painting;
    namespace reg = proto::reg;
    const auto tags = changed([](std::vector<Tags::Registry>& all) {
        one(all, "minecraft:worldgen/biome", "minecraft:spawns_cold_variant_farm_animals").members = {
            reg::worldgen_biome::kPlains};
        one(all, kItem, "minecraft:sulfur_cube_archetype/bouncy").members.push_back(gen::item::kStick);
        one(all, "minecraft:painting_variant", "minecraft:placeable").members = {1};
    });
    const auto of_a_stick = [] {
        const auto at = std::ranges::find(cube::kSwallowed, gen::item::kStick, &cube::Swallowed::item);
        return at != std::end(cube::kSwallowed);
    };
    const auto coat = [](u32 biome) {
        const entity::VariantChoice* const of = entity::variant_choice[entity::kCowVariants];
        return !of ? ~0u : of->pick({biome, 0.0}, [](auto&&) { return false; }, [](u32) { return 0u; });
    };
    ASSERT_FALSE(of_a_stick());
    ASSERT_FALSE(entity::variant_choice[entity::kCowVariants]);
    {
        const With with(tags);
        EXPECT_EQ(coat(reg::worldgen_biome::kPlains), reg::cow_variant::kCold);
        EXPECT_EQ(coat(reg::worldgen_biome::kSnowyPlains), reg::cow_variant::kTemperate);
        EXPECT_FALSE(entity::variant_choice[entity::kWolfVariants]);  // (nothing of theirs is another)
        EXPECT_TRUE(of_a_stick());
        EXPECT_FALSE(painting::kVariants[0].placeable);
        EXPECT_TRUE(painting::kVariants[1].placeable);
    }
    EXPECT_FALSE(of_a_stick());
    EXPECT_FALSE(entity::variant_choice[entity::kCowVariants]);
    EXPECT_TRUE(painting::kVariants[0].placeable);
    // With the tag gone no biome is one of the cold ("requiredBiomes.contains(biome)"), whatever it held.
    std::vector<Tags::Registry> all = Tags::of_the_jar().all(), gone;
    std::erase_if(of(all, "minecraft:worldgen/biome"), [&](const Tags::Tag& t) {
        if (t.name != "minecraft:spawns_cold_variant_farm_animals") return false;
        gone.push_back({"minecraft:worldgen/biome", {t}});
        return true;
    });
    ASSERT_EQ(gone.size(), 1u);
    const With with(std::make_shared<const Tags>(all, gone));
    EXPECT_EQ(coat(reg::worldgen_biome::kSnowyPlains), reg::cow_variant::kTemperate);
}

// ...and what is made anew of it, section by section, is what all of it would be, whatever the tags come to hold: against the
// long way, with chunks of all that has something to do with a tag.
TEST(PackTagTables, WhatIsMadeAnewOfAChunkIsWhatAllOfItWouldBe) {
    std::mt19937 draw(9);
    constexpr u32 kPalette[] = {blk::kAir,         blk::kGrassBlock, blk::kDirt,     blk::kStone,          blk::kSnow,
                                blk::kWater,       blk::kLava,       blk::kFire,     blk::kKelp,           blk::kNetherrack,
                                blk::kMycelium,    blk::kLadder,     blk::kCobweb,   blk::kWarpedNylium,   blk::kAir,
                                blk::kCopperBlock, blk::kVine,       blk::kCampfire, blk::kSweetBerryBush, blk::kPointedDripstone,
                                blk::kAir,         blk::kAir};
    const auto shuffled = [&] {
        return changed([&](std::vector<Tags::Registry>& all) {
            for (const std::string_view key : {kBlock, std::string_view("minecraft:fluid")})
                for (Tags::Tag& t : of(all, key)) {
                    std::erase_if(t.members, [&](u32) { return draw() % 3 == 0; });
                    if (draw() % 2 == 0)
                        t.members.push_back(key == kBlock ? block(kPalette[draw() % std::size(kPalette)]) : 1 + draw() % 4);
                    std::ranges::sort(t.members), t.members.erase(std::ranges::unique(t.members).begin(), t.members.end());
                }
        });
    };
    world::SectionAllocator alloc;
    InForce tables;
    for (u32 round = 0; round < 24; ++round) {
        auto c = std::make_unique<world::Chunk>();
        c->sections_count = 5;
        for (u32 si = 0; si < c->sections_count; ++si) {
            std::vector<BlockState> states(world::Section::kVolume);
            const u32 kinds = 1 + draw() % 6;
            u32 of_these[6];
            for (u32& k : of_these) k = kPalette[draw() % std::size(kPalette)];
            for (BlockState& s : states) s = static_cast<BlockState>(of_these[draw() % kinds]);
            c->sections[si].assign(alloc, states.data());
        }
        c->facts_by = world::state_tables.number;
        world::count_random_ticks(*c), world::fill_section_masks(*c);
        const auto facts = [&] {
            std::vector<u32> out{c->large_sections,  c->entity_sections,  c->fall_sections,   c->danger_sections,
                                 c->poi_sections,    c->ticking_sections, c->always_sections, c->dying_sections,
                                 c->target_sections, c->filled_sections,  c->fluid_sections};
            for (u32 si = 0; si < c->sections_count; ++si)
                for (const u32 n : {c->random[si].always, c->random[si].dying, c->random[si].targets}) out.push_back(n);
            return out;
        };
        for (u32 reload = 0; reload < 3; ++reload) {
            const auto tags = shuffled();
            tables.put(reload == 2 ? nullptr : tables_of(tags.get(), nullptr));
            world::renew_facts(*c);
            const std::vector<u32> made = facts();
            world::count_random_ticks(*c), world::fill_section_masks(*c);
            EXPECT_EQ(made, facts()) << "round " << round << ", reload " << reload;
        }
        for (u32 si = 0; si < world::kMaxSections; ++si) c->sections[si].release(alloc);
    }
}

// A chunk that a worker read by the tables of before, and that the game takes in when they are others already: `pump` has time
// for one of two, and there is a reload before it comes to the other.
TEST(PackTagTables, AChunkThatIsOnItsWayFollows) {
    world::FlatGenerator gen(-64, 24, world::FlatGenerator::default_layers(), 39);
    world::Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.request(0, 0), dim.request(1, 0);
    for (u64 tick = 1; tick < 100 && !dim.find(0, 0) && !dim.find(1, 0); ++tick) dim.pump(tick, 1);  // (a deadline long past)
    const world::Chunk *first = dim.find(0, 0), *second = dim.find(1, 0);
    ASSERT_TRUE((first != nullptr) != (second != nullptr)) << "one of them is in the world, and one waits";
    const u32 bedrock = block(blk::kBedrock);
    const auto tags = changed([&](std::vector<Tags::Registry>& all) {
        one(all, kBlock, "minecraft:fall_damage_resetting").members.push_back(bedrock);
    });
    InForce tables;
    tables.put(tables_of(tags.get(), nullptr));
    dim.follow_state_tables();  // (the one that is there; as Game::Packs::take_over)
    dim.pump(100);
    first = dim.find(0, 0), second = dim.find(1, 0);
    ASSERT_TRUE(first && second);
    EXPECT_NE(first->fall_sections, 0u);
    EXPECT_EQ(second->fall_sections, first->fall_sections);
}

// What is generated goes by the tables of the start, however often they are changed behind it (AGENTS.md, rule 12: a chunk is a
// function of the seed): what a fence and a wall join, and of which biomes an animal is.
TEST(PackTagTables, WhatIsGeneratedGoesByTheStart) {
    const struct Kept {
        world::StartTables was = world::start_tables;
        ~Kept() { world::start_tables = was; }
    } kept;
    const auto joins = [](const u8* table) { return std::vector<u8>(table, table + world::state::kCount); };
    const auto start = changed([](std::vector<Tags::Registry>& all) {
        one(all, kBlock, "minecraft:walls").members.push_back(block(blk::kStone));
        one(all, "minecraft:worldgen/biome", "minecraft:spawns_cold_variant_farm_animals").members = {
            proto::reg::worldgen_biome::kPlains};
    });
    const auto later = changed([](std::vector<Tags::Registry>& all) {
        one(all, kBlock, "minecraft:walls").members.clear();
        one(all, kBlock, "minecraft:fences").members.clear();
        one(all, kBlock, "minecraft:wall_post_override").members.clear();
        one(all, "minecraft:worldgen/biome", "minecraft:spawns_cold_variant_farm_animals").members.clear();
    });
    InForce tables;
    tables.put(tables_of(start.get(), nullptr)), tables.started();
    const std::vector<u8> connect = joins(world::state::kConnect), above = joins(world::state::kWallAbove);
    EXPECT_TRUE(connect[blk::kStone] & world::state::kConnectWall);
    for (u32 reload = 0; reload < 3; ++reload) {
        tables.put(reload == 1 ? nullptr : tables_of(later.get(), nullptr));
        EXPECT_NE(joins(world::state::kConnect), connect);
        EXPECT_EQ(joins(world::start_tables.connect), connect) << "reload " << reload;
        EXPECT_EQ(joins(world::start_tables.wall_above), above) << "reload " << reload;
        EXPECT_TRUE(world::start_tables.has(gen::mobs::kColdBiomes, proto::reg::worldgen_biome::kPlains));
        EXPECT_FALSE(tag::has(gen::mobs::kColdBiomes, proto::reg::worldgen_biome::kPlains));
    }
}
