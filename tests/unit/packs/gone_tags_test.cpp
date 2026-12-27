// SPDX-License-Identifier: GPL-3.0-or-later
// A set that was read once and names a tag, behind a `/reload` that leaves no tag of that name (proto::Tags::Use): whoever asks
// it has nobody, whoever goes through it has who last was in it. **Each user has a row here**, with the method of the jar that
// says which of the two it is (26.3): whoever reads another set enters it.
#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../stack_bytes.hpp"
#include "item/food.hpp"
#include "item/patched.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "numbers.hpp"
#include "proto/tags.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/loot_table.hpp"
#include "server/items/predicates.hpp"
#include "server/packs/block_transformer.hpp"
#include "server/packs/enchantment_effects.hpp"
#include "server/packs/enchantment_provider.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/state_provider.hpp"

namespace {

namespace comp = proto::gen::component;
using namespace server;
using namespace server::packs;
using pack_numbers::PackNumbers;
using pack_numbers::Strings;
using proto::Tags;
using Use = Tags::Use;
using Numbered = std::vector<u32>;

constexpr const char* kRegistries[] = {
    "minecraft:item",         "minecraft:block",         "minecraft:fluid",          "minecraft:entity_type",
    "minecraft:damage_type",  "minecraft:mob_effect",    "minecraft:potion",         "minecraft:attribute",
    "minecraft:enchantment",  "minecraft:instrument",    "minecraft:jukebox_song",   "minecraft:trim_material",
    "minecraft:trim_pattern", "minecraft:villager_type", "minecraft:worldgen/biome", "minecraft:worldgen/structure"};

// The jar's tags, and #x:mine in each of these registries, with its second entry; or that gone, and what it held.
std::unique_ptr<const Tags> tags_with(bool there) {
    std::vector<Tags::Registry> all = Tags::of_the_jar().all(), gone;
    for (const char* const key : kRegistries) {
        const Tags::Tag mine{"x:mine", {1}};
        if (!there) {
            gone.push_back({key, {mine}});
            continue;
        }
        auto its = std::ranges::find(all, key, &Tags::Registry::key);
        if (its == all.end()) its = all.insert(all.end(), {key, {}});
        its->tags.push_back(mine);
    }
    return std::make_unique<const Tags>(std::move(all), std::move(gone));
}

struct User {
    const char* vanilla;
    Use use;
    std::function<Numbered(bool again)> has;  // what it has by the thread's tags; `again`: it is read a second time
};

template <class List>
Numbered of(const List& list) {
    return {list.begin(), list.end()};
}

bool reads(LootReading& r, nbt::Tag t, ItemFilter& out) { return read_item_filter(r, t, out); }
bool reads(LootReading& r, nbt::Tag t, BlockFilter& out) { return read_block_filter(r, t, out); }
bool reads(LootReading& r, nbt::Tag t, LocationFilter& out) { return read_location_filter(r, t, out); }
bool reads(LootReading& r, nbt::Tag t, EntityFilter& out) { return read_entity_filter(r, t, out); }
bool reads(LootReading& r, nbt::Tag t, DamageFilter& out) { return read_damage_filter(r, t, out); }
bool reads(LootReading& r, nbt::Tag t, ComponentTest& out) { return read_component_test(r, t, out); }
bool reads(LootReading& r, nbt::Tag t, ItemModifier& out) { return read_item_modifier(r, t, out); }
bool reads(LootReading& r, nbt::Tag t, LootEntry& out) { return read_loot_entry(r, t, out); }

// What is read out of a tag as a file of a loot table has it.
template <class Out, class Pick>
std::function<Numbered(bool)> read(const char* snbt, Pick pick, Out out = {}) {
    return [=](bool again) {
        base::ByteBuf bytes;
        nbt::SnbtError wrong;
        EXPECT_TRUE(nbt::read_snbt_fully(snbt, bytes, wrong)) << snbt;
        nbt::Doc doc;
        EXPECT_EQ(doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone) << snbt;
        std::string why;
        LootReading r{nullptr, why};
        r.again = again;
        Out made = out;
        EXPECT_TRUE(reads(r, doc.root(), made)) << snbt << ": " << why;
        return of(pick(made));
    };
}
// ...of a predicate of one component.
template <class Pick>
std::function<Numbered(bool)> test_of(ComponentTest::Kind kind, const char* snbt, Pick pick) {
    ComponentTest out;
    out.kind = kind;
    return read<ComponentTest>(snbt, pick, out);
}

void each_does_as_vanilla(const std::vector<User>& all) {
    const auto with = tags_with(true), without = tags_with(false);
    for (const User& user : all) {
        {
            const proto::ThreadTags now(with.get());
            EXPECT_EQ(user.has(false), Numbered{1}) << user.vanilla << ", with the tag";
        }
        const proto::ThreadTags now(without.get());
        EXPECT_EQ(user.has(true), user.use == Use::kAsked ? Numbered{} : Numbered{1}) << user.vanilla << ", with the tag gone";
    }
}

}  // namespace

TEST(PackGoneTags, ItIsInNobodyAndHasWhoLastWas) {
    const auto with = tags_with(true), without = tags_with(false);
    for (const Use use : {Use::kAsked, Use::kWalked}) {
        ASSERT_TRUE(with->find("minecraft:item", "x:mine", use));
        EXPECT_EQ(with->find("minecraft:item", "x:mine", use), with->find("minecraft:item", "x:mine"));
        EXPECT_EQ(without->find("minecraft:item", "x:none", use), nullptr);
    }
    EXPECT_EQ(without->find("minecraft:item", "x:mine"), nullptr);
    EXPECT_EQ(without->find("minecraft:item", "x:mine", Use::kAsked), nullptr);
    ASSERT_TRUE(without->find("minecraft:item", "x:mine", Use::kWalked));
    EXPECT_EQ(without->find("minecraft:item", "x:mine", Use::kWalked)->members, Numbered{1});
}

// Conditions, functions and tables that are read once: a trade's, an enchantment's.
TEST(PackGoneTags, WhatIsReadAsLootIs) {
    using Asks = ComponentTest;
    each_does_as_vanilla({
        {"ItemPredicate.test: itemStack.is(items)", Use::kAsked,
         read<ItemFilter>("{items:'#x:mine'}", [](const ItemFilter& f) { return f.items; })},
        {"BlockPredicate.matches: state.is(blocks)", Use::kAsked,
         read<BlockFilter>("{blocks:'#x:mine'}", [](const BlockFilter& f) { return f.blocks; })},
        {"FluidPredicate.matches: state.is(fluids)", Use::kAsked,
         read<LocationFilter>("{fluid:{fluids:'#x:mine'}}", [](const LocationFilter& f) { return f.fluid.at(0).fluids; })},
        {"LocationPredicate.matches: biomes.contains(biome)", Use::kAsked,
         read<LocationFilter>("{biomes:'#x:mine'}", [](const LocationFilter& f) { return f.biomes; })},
        {"LocationPredicate.matches: StructureManager.getStructureWithPieceAt(pos, structures): HolderSet.contains", Use::kAsked,
         read<LocationFilter>("{structures:'#x:mine'}", [](const LocationFilter& f) { return f.structures; })},
        {"EntityTypePredicate.matches: types.contains(type)", Use::kAsked,
         read<EntityFilter>("{entity_type:'#x:mine'}", [](const EntityFilter& f) { return f.parts.at(0).types; })},
        {"TagPredicate.matches, of damage: holder.is(tag)", Use::kAsked,
         read<DamageFilter>("{tags:[{id:'#x:mine',expected:1b}]}", [](const DamageFilter& f) { return f.tags.at(0).types; })},
        {"AttributeModifiersPredicate.EntryPredicate.test: attribute.contains(modifier)", Use::kAsked,
         test_of(Asks::kAttributeModifiers, "{modifiers:{contains:[{attribute:'#x:mine'}]}}",
                 [](const Asks& t) { return t.all.contains.at(0).attributes; })},
        {"PotionsPredicate.matches: potions.contains(potion)", Use::kAsked,
         test_of(Asks::kPotions, "{potions:'#x:mine'}", [](const Asks& t) { return t.set[0]; })},
        {"TrimPredicate.matches: material.contains(material)", Use::kAsked,
         test_of(Asks::kTrim, "{material:'#x:mine'}", [](const Asks& t) { return t.set[0]; })},
        {"TrimPredicate.matches: pattern.contains(pattern)", Use::kAsked,
         test_of(Asks::kTrim, "{pattern:'#x:mine'}", [](const Asks& t) { return t.set[1]; })},
        {"VillagerTypePredicate.matches: villagerTypes.contains(type)", Use::kAsked,
         test_of(Asks::kVillagerVariant, "'#x:mine'", [](const Asks& t) { return t.set[0]; })},
        {"JukeboxPlayablePredicate.matches: song.iterator()", Use::kWalked,
         test_of(Asks::kJukeboxPlayable, "{song:'#x:mine'}", [](const Asks& t) { return t.set[0]; })},
        {"EnchantmentPredicate.containedIn: enchantments.iterator()", Use::kWalked,
         test_of(Asks::kEnchantments, "[{enchantments:'#x:mine'}]",
                 [](const Asks& t) { return t.enchantments.at(0).enchantments; })},
        {"EnchantRandomlyFunction.run: options.stream()", Use::kWalked,
         read<ItemModifier>("{type:enchant_randomly,options:'#x:mine'}", [](const ItemModifier& m) { return m.ids; })},
        {"EnchantWithLevelsFunction.run: EnchantmentHelper.enchantItem(.., options)", Use::kWalked,
         read<ItemModifier>("{type:enchant_with_levels,levels:3,options:'#x:mine'}",
                            [](const ItemModifier& m) { return m.ids; })},
        {"SetInstrumentFunction.run: options.getRandomElement(random)", Use::kWalked,
         read<ItemModifier>("{type:set_instrument,options:'#x:mine'}", [](const ItemModifier& m) { return m.ids; })},
        {"ExplorationMapFunction.run: ServerLevel.findNearestMapStructure(destination, ..)", Use::kWalked,
         read<ItemModifier>("{type:exploration_map,destination:'#x:mine'}",
                            [](const ItemModifier& m) { return m.map.structures; })},
        {"TagEntry: a stack of each of its items", Use::kWalked,
         read<LootEntry>("{type:tag,items:'#x:mine'}", [](const LootEntry& e) { return e.items; })},
    });
}

// A tag that is gone is known to be another, and so is one that is there again - and each once.
TEST(PackGoneTags, WhoReadOneIsToldThatItWentAndThatItCame) {
    const auto with = tags_with(true), without = tags_with(false);
    const auto read_by = [](const Tags& tags) {
        const proto::ThreadTags now(&tags);
        std::vector<TagRead> read;
        base::ByteBuf bytes;
        nbt::SnbtError wrong;
        nbt::Doc doc;
        EXPECT_TRUE(nbt::read_snbt_fully("{items:'#x:mine'}", bytes, wrong));
        EXPECT_EQ(doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        std::string why;
        LootReading r{nullptr, why};
        r.tags = &read, r.again = true;
        ItemFilter out;
        EXPECT_TRUE(read_item_filter(r, doc.root(), out)) << why;
        return read;
    };
    const std::vector<TagRead> before = read_by(*with), after = read_by(*without);
    ASSERT_TRUE(before.size() == 1 && after.size() == 1);
    EXPECT_FALSE(before[0].is_another_in(*with));
    EXPECT_TRUE(before[0].is_another_in(*without));
    EXPECT_FALSE(after[0].is_another_in(*without));
    EXPECT_TRUE(after[0].is_another_in(*with));
}

// What a stack says of itself.
TEST(PackGoneTags, WhatAStackHas) {
    const auto set_of = [](const char* registry) {
        const std::string name = "x:mine";
        std::vector<u8> bytes{0, static_cast<u8>(name.size())};
        bytes.insert(bytes.end(), name.begin(), name.end());
        return std::pair{bytes, std::string_view(registry)};
    };
    each_does_as_vanilla({
        {"Tool.getMiningSpeed, Repairable, Equippable, BlocksAttacks, DamageResistant: contains", Use::kAsked,
         [=](bool) {
             const auto [bytes, registry] = set_of("minecraft:item");
             proto::Reader in(bytes);
             const item::Holders set(in, registry);
             Numbered has;
             for (u32 n = 0; n < 8; ++n)
                 if (set.has(n)) has.push_back(n);
             return has;
         }},
        {"RemoveStatusEffectsConsumeEffect.apply: effects.iterator()", Use::kWalked,
         [meal = std::make_shared<item::ItemStack>()](bool again) {
             // (Somebody has it when the tag goes: none can be read from then on.)
             if (!again)
                 *meal = stack_bytes::stack(
                     "{id:stick,components:{consumable:{on_consume_effects:[{type:remove_effects,effects:'#x:mine'}]}}}");
             item::ConsumeEffects all = item::edible_of(*meal).effects;
             item::ConsumeEffect one;
             std::vector<item::EffectInstance> room;
             EXPECT_TRUE(all.next(one, room));
             Numbered has;
             for (u32 n = 0; n < 64; ++n)
                 if (one.removes >> n & 1) has.push_back(n);
             return has;
         }},
    });
}

namespace {

// Kinds of a pack's that are read once, and followed by with_tags: what a block becomes, what a mob's sword is enchanted with,
// what an enchantment does.
struct PackGoneSets : PackNumbers {
    std::unique_ptr<Run> now;

    OfTheStart read_with(const Tags& tags, const Strings& files) {
        put("a", files);
        now.reset(), now = run({"a"});
        const Resources all = laid({"a"});
        const Numbers numbers;
        Problems problems(all);
        const Compilation lines;
        const proto::ThreadTags of_these(&tags);
        const Reading r{all, numbers, problems, lines, nullptr, &tags};
        Once made;
        read_enchantment_providers(r, made), read_transformers(r, made), read_enchantments(r, made);
        for (const auto& w : problems.all()) ADD_FAILURE() << w.id << ": " << w.what;
        return std::move(made.start);
    }
};
std::string becomes(const std::string& name, const std::string& provider) {
    return "x/block_transformer/" + name + ".json=[{\"block_state_provider\":" + provider + "}]";
}
std::string if_it_is(const std::string& predicate) {
    return R"({"type":"rule_based","rules":[{"if_true":)" + predicate + R"(,"then":{"id":"clay"}}]})";
}
std::string does(const std::string& name, const std::string& effect) {
    return "x/enchantment/" + name +
           R"(.json={"description":"e","supported_items":"stick","weight":1,"max_level":1,"min_cost":{"base":1,)"
           R"("per_level_above_first":1},"max_cost":{"base":9,"per_level_above_first":1},"anvil_cost":1,"slots":["mainhand"],)"
           R"("effects":{"minecraft:tick":[{"effect":)" +
           effect + "}]}}";
}

}  // namespace

TEST_F(PackGoneSets, WhatIsReadOnceIs) {
    const auto with = tags_with(true), without = tags_with(false);
    const OfTheStart start = read_with(
        *with, {becomes("blocks", if_it_is(R"({"type":"matching_blocks","blocks":"#x:mine"})")),
                becomes("tag", if_it_is(R"({"type":"matching_block_tag","tag":"x:mine"})")),
                becomes("fluids", if_it_is(R"({"type":"matching_fluids","fluids":"#x:mine"})")),
                becomes("biomes", if_it_is(R"({"type":"matching_biomes","biomes":"#x:mine"})")),
                becomes("random", R"({"type":"random_block","blocks":"#x:mine"})"),
                R"(x/enchantment_provider/a.json={"type":"by_cost","enchantments":"#x:mine","cost":9})",
                does("blast", R"({"type":"explode","radius":1,"block_interaction":"none","small_particle":{"type":"poof"},)"
                              R"("large_particle":{"type":"poof"},"sound":"entity.pig.ambient","immune_blocks":"#x:mine"})"),
                does("give", R"({"type":"apply_mob_effect","to_apply":"#x:mine","min_duration":1,"max_duration":1,)"
                             R"("min_amplifier":0,"max_amplifier":0})"),
                does("call", R"({"type":"summon_entity","entity":"#x:mine"})")});
    ASSERT_TRUE(start.transformers && start.providers && start.effects);

    struct Sets {
        std::shared_ptr<const BlockTransformers> blocks;
        std::shared_ptr<const EnchantmentProviders> providers;
        std::shared_ptr<const EnchantmentEffects> effects;
    };
    const auto by = [&](const Tags& tags) {
        const proto::ThreadTags now(&tags);
        return Sets{with_tags(start.transformers, tags, nullptr), with_tags(start.providers, tags, nullptr),
                    with_tags(start.effects, tags, nullptr)};
    };
    const Sets there = by(*with), gone = by(*without), again = [&] {
        const proto::ThreadTags now(with.get());
        return Sets{with_tags(gone.blocks, *with, nullptr), with_tags(gone.providers, *with, nullptr),
                    with_tags(gone.effects, *with, nullptr)};
    }();
    const auto number = [](u32 registry, std::string_view id) { return proto::reg::find(proto::reg::registries[registry], id); };
    const auto provider = [=](const Sets& s, std::string_view id) -> const StateProvider& {
        return s.blocks->all.at(number(proto::reg::block_transformer::kRegistry, id))->front().provider;
    };
    const auto effect = [=](const Sets& s, std::string_view id) -> const EntityEffect& {
        return s.effects->all.at(number(proto::reg::enchantment::kRegistry, id))->effects.at(0).second.at(0).effect;
    };
    const struct {
        const char* vanilla;
        Use use;
        std::function<const NamedSet&(const Sets&)> of;
    } users[] = {
        {"MatchingBlocksPredicate.test: state.is(blocks)", Use::kAsked,
         [=](const Sets& s) -> const NamedSet& { return provider(s, "x:blocks").rules.at(0).set; }},
        {"MatchingBlockTagPredicate.test: state.is(tag)", Use::kAsked,
         [=](const Sets& s) -> const NamedSet& { return provider(s, "x:tag").rules.at(0).set; }},
        {"MatchingFluidsPredicate.test: fluidState.is(fluids)", Use::kAsked,
         [=](const Sets& s) -> const NamedSet& { return provider(s, "x:fluids").rules.at(0).set; }},
        {"MatchingBiomesPredicate.test: biomes.contains(biome)", Use::kAsked,
         [=](const Sets& s) -> const NamedSet& { return provider(s, "x:biomes").rules.at(0).set; }},
        {"RandomBlockStateProvider: blocks.getRandomElement(random)", Use::kWalked,
         [=](const Sets& s) -> const NamedSet& { return provider(s, "x:random").blocks; }},
        {"EnchantmentsByCost.enchant: enchantments.stream()", Use::kWalked,
         [=](const Sets& s) -> const NamedSet& {
             return s.providers->all.at(number(proto::reg::enchantment_provider::kRegistry, "x:a"))->enchantments;
         }},
        {"SimpleExplosionDamageCalculator.getBlockExplosionResistance: block.is(immuneBlocks)", Use::kAsked,
         [=](const Sets& s) -> const NamedSet& { return effect(s, "x:blast").explosion->immune; }},
        {"ApplyMobEffect.apply: toApply.getRandomElement(random)", Use::kWalked,
         [=](const Sets& s) -> const NamedSet& { return effect(s, "x:give").set; }},
        {"SummonEntityEffect.apply: entityTypes.getRandomElement(random)", Use::kWalked,
         [=](const Sets& s) -> const NamedSet& { return effect(s, "x:call").set; }},
    };
    for (const auto& user : users) {
        EXPECT_EQ(user.of(there).use, user.use) << user.vanilla;
        EXPECT_EQ(of(user.of(there).members), Numbered{1}) << user.vanilla << ", with the tag";
        EXPECT_EQ(of(user.of(gone).members), user.use == Use::kAsked ? Numbered{} : Numbered{1})
            << user.vanilla << ", with the tag gone";
        EXPECT_EQ(user.of(gone).has(1), user.use == Use::kWalked) << user.vanilla;
        EXPECT_EQ(of(user.of(again).members), Numbered{1}) << user.vanilla << ", with it there again";
    }
}
