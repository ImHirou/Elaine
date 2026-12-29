// SPDX-License-Identifier: GPL-3.0-or-later
// Loot tables, conditions, modifiers and numbers that are read while the server runs (server/items/loot_context.hpp,
// loot_table.hpp, jar_loot.hpp), without a game: what each makes of a level that a test has made up. Every expectation is worked
// out by hand from the 26.3 jar, or is the jar's own table's. That a table gives in vanilla's order what vanilla's does, stack by
// stack, is ChestLoot's (chest_loot_test.cpp) - and what an item predicate is that a line writes: ItemPredicates, below.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

#include "../loot_world.hpp"
#include "entity/damage.hpp"
#include "item/codec.hpp"
#include "item/food.hpp"
#include "item/patched.hpp"
#include "item/recipes.hpp"
#include "server/commands/command.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_table.hpp"
#include "server/items/loot_validation.hpp"
#include "server/items/slot_source.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace {

using namespace server;
using item::ItemStack;
using proto::BlockPos;
namespace it = proto::gen::item;
namespace et = proto::gen::entity_type;

std::string told(const ItemStack& s) {
    if (s.empty()) return "-";
    return std::string(world::item_name(s.item()).substr(10)) + "*" + std::to_string(s.count());
}
std::string told(const std::vector<ItemStack>& all) {
    std::string out;
    for (const ItemStack& s : all) out += (out.empty() ? "" : " ") + told(s);
    return out;
}
ItemStack of(std::string_view text, u32 count = 1) {  // as /give reads it
    cmd::ItemArg arg;
    cmd::Error err;
    u32 cursor = 0;
    EXPECT_TRUE(cmd::parse_item(text, cursor, false, arg, err)) << text << ": " << err.message.plain();
    return arg.stack.with_count(count);
}

// What a line reads there; what is wrong with it, for a value that is none.
bool read(std::string_view text, cmd::Type type, cmd::Value& v, std::string& why, const packs::Library* packs = nullptr) {
    cmd::Error err;
    u32 cursor = 0;
    if (cmd::parse_loot(text, cursor, packs, type, v, err)) return true;
    why = err.message.plain() + " @" + std::to_string(err.cursor);
    return false;
}

struct Case {
    LootWorld level;
    Script script;
    LootContext ctx{level, script.draws()};

    bool holds(std::string_view text) {
        cmd::Value v;
        std::string why;
        if (!read(text, cmd::Type::kLootPredicate, v, why, level.packs())) return ADD_FAILURE() << text << ": " << why, false;
        return server::holds(*v.condition, ctx);
    }
    std::string whole(std::string_view text) {
        cmd::Value v;
        std::string why;
        i32 n;
        if (!read(text, cmd::Type::kIntProvider, v, why, level.packs())) return why;
        return int_unsafe(*v.provider, ctx, n, &why) ? std::to_string(n) : why;
    }
    float part(std::string_view text) {
        cmd::Value v;
        std::string why;
        float n = 0.0f;
        if (!read(text, cmd::Type::kFloatProvider, v, why, level.packs())) return ADD_FAILURE() << text << ": " << why, 0.0f;
        EXPECT_TRUE(float_unsafe(*v.provider, ctx, n, &why)) << why;
        return n;
    }
    std::string drops(std::string_view text) {
        cmd::Value v;
        std::string why;
        if (!read(text, cmd::Type::kLootTable, v, why, level.packs())) return why;
        const LootTable* const table = v.text.empty() ? v.table.get() : named_loot_table(level.packs(), v.text);
        std::vector<ItemStack> out;
        random_items(*table, ctx, out);
        return told(out);
    }
};

// ---------------------------------------------------------------------------- the jar's own

TEST(JarLoot, AllOfItIsRead) {
    ASSERT_GT(jar_table_count(), 1000u);
    std::vector<std::string> unread;
    for (u32 i = 0; i < jar_table_count(); ++i) {
        if (i) {
            EXPECT_LT(jar_table_name(i - 1), jar_table_name(i));
        }
        EXPECT_EQ(jar_table_named(jar_table_name(i)), i);
        if (!jar_table(i)) unread.emplace_back(jar_table_name(i));
    }
    for (const LootRegistry of : {LootRegistry::kPredicate, LootRegistry::kInt, LootRegistry::kFloat})
        each_loot_name(nullptr, of, [&](std::string_view id) {
            if (!loot_name_there(nullptr, of, id)) unread.emplace_back(id);
        });
    EXPECT_EQ(unread, std::vector<std::string>{});
    EXPECT_EQ(jar_table_name(jar_table_of_block(world::block_of(proto::gen::block::kStone))), "minecraft:blocks/stone");
    EXPECT_EQ(jar_table_of_block(world::block_of(world::kAir)), kNoTable);
    EXPECT_EQ(jar_table_name(jar_table_of_type(et::kPig)), "minecraft:entities/pig");
    EXPECT_FALSE(loot_name_there(nullptr, LootRegistry::kTable, "minecraft:blocks/nonsense"));
    EXPECT_FALSE(loot_name_there(nullptr, LootRegistry::kModifier, "minecraft:blocks/stone"));
}

TEST(JarLoot, ABlockGivesItsToolWhatTheTableSays) {
    Case c;
    const ItemStack pick = of("diamond_pickaxe"), silk = of("diamond_pickaxe[enchantments={silk_touch:1}]"),
                    lucky = of("diamond_pickaxe[enchantments={fortune:3}]");
    c.ctx.has_origin = true;
    c.ctx.tool = &pick;
    EXPECT_EQ(c.drops("blocks/stone"), "cobblestone*1");
    EXPECT_EQ(c.drops("minecraft:blocks/diamond_ore"), "diamond*1");
    c.ctx.tool = &silk;
    EXPECT_EQ(c.drops("blocks/diamond_ore"), "diamond_ore*1");
    // OreDrops: "count * (Math.max(random.nextInt(level + 2) - 1, 0) + 1)"
    c.ctx.tool = &lucky;
    c.script.ints = {4};
    EXPECT_EQ(c.drops("blocks/diamond_ore"), "diamond*4");
    // "random.nextFloat() <= 1.0F / radius"
    const float radius = 4.0f;
    c.ctx.explosion_radius = &radius, c.ctx.tool = &pick;
    c.script = {{}, {0.26f}};
    EXPECT_EQ(c.drops("blocks/stone"), "");
    c.script = {{}, {0.25f}};
    EXPECT_EQ(c.drops("blocks/stone"), "cobblestone*1");
}

TEST(JarLoot, AMobGivesItsRawOrRoasted) {
    Case c;
    c.level.all[7].type = et::kPig;
    c.level.all[7].flags.living = true;
    c.ctx.of(LootTarget::kThis) = 7;
    c.script.ints = {2};  // one to three
    EXPECT_EQ(c.drops("entities/pig"), "porkchop*3");
    c.level.all[7].flags.on_fire = true;
    EXPECT_EQ(c.drops("entities/pig"), "cooked_porkchop*1");
}

// ---------------------------------------------------------------------------- what is written

TEST(LootReading, SaysWhatIsWrong) {
    cmd::Value v;
    std::string why;
    const auto no = [&](std::string_view text, cmd::Type type) {
        EXPECT_FALSE(read(text, type, v, why)) << text;
        return why;
    };
    EXPECT_EQ(no("nonsense", cmd::Type::kLootTable),
              "Can't find element 'minecraft:nonsense' in registry 'minecraft:loot_table' @8");
    EXPECT_EQ(no("a:b", cmd::Type::kLootPredicate), "Can't find element 'a:b' in registry 'minecraft:predicate' @3");
    EXPECT_EQ(no("a:b", cmd::Type::kIntProvider), "Can't find element 'a:b' in registry 'minecraft:context_int_provider' @3");
    const std::string begins = "Failed to parse structure: ";
    EXPECT_EQ(no("{type:nonsense}", cmd::Type::kLootPredicate).substr(0, begins.size() + 25),
              begins + "Unknown type of condition");
    EXPECT_EQ(no("{pools:[{rolls:1,entries:[{type:item}]}]}", cmd::Type::kLootTable).substr(0, begins.size()), begins);
    EXPECT_EQ(no("{pools:[{rolls:1,entries:[{type:loot_table,value:'a:b'}]}]}", cmd::Type::kLootTable).substr(0, begins.size()),
              begins);
    EXPECT_EQ(no("{", cmd::Type::kLootTable).find(begins), std::string::npos);  // SNBT's own complaint
    // DIRECT_CODEC, by which a line's value is read, has no names: they are written without quotes. (In what is written out they
    // have them; and of a modifier a name in quotes is a list of one.)
    EXPECT_EQ(no("\"minecraft:blocks/dirt\"", cmd::Type::kLootTable).substr(0, begins.size()), begins);
    EXPECT_EQ(no("\"minecraft:tool/can_shear\"", cmd::Type::kLootPredicate).substr(0, begins.size()), begins);
    EXPECT_EQ(no("\"minecraft:brewing/uses_default\"", cmd::Type::kIntProvider).substr(0, begins.size()), begins);
    EXPECT_TRUE(read("{type:inverted,term:\"minecraft:tool/can_shear\"}", cmd::Type::kLootPredicate, v, why)) << why;
    ASSERT_TRUE(read("blocks/stone", cmd::Type::kLootTable, v, why));
    EXPECT_EQ(v.text, "minecraft:blocks/stone");
    ASSERT_TRUE(read("{}", cmd::Type::kLootTable, v, why));
}

TEST(LootTables, RollAndChooseAsTheyAreWritten) {
    Case c;
    EXPECT_EQ(c.drops("{}"), "");
    EXPECT_EQ(c.drops("{pools:[{rolls:2,entries:[{type:item,name:stone}]},{rolls:1,entries:[{type:item,name:dirt}]}]}"),
              "stone*1 stone*1 dirt*1");
    // A pool draws among the weights of those that may be: stone 1, dirt 3. "random.nextInt(4)": 0, then 1.
    const std::string two = "{pools:[{rolls:2,entries:[{type:item,name:stone},{type:item,name:dirt,weight:3}]}]}";
    c.script = {{0, 1}, {}};
    EXPECT_EQ(c.drops(two), "stone*1 dirt*1");
    // The first of the children that may be; all of them until one may not be; all of them.
    const std::string no = "condition:{type:killed_by_player}";
    const auto of_kind = [&](const std::string& kind) {
        return c.drops("{pools:[{rolls:1,entries:[{type:" + kind + ",children:[{type:item,name:stone},{type:item,name:dirt," +
                       no + "},{type:item,name:sand}]}]}]}");
    };
    c.script = {{0}, {}};
    EXPECT_EQ(of_kind("alternatives"), "stone*1");
    c.script = {{1}, {}};
    EXPECT_EQ(of_kind("group"), "sand*1");
    c.script = {{1}, {}};
    EXPECT_EQ(of_kind("sequence"), "stone*1");  // (one is left of them, and nothing is drawn)
    // createStackSplitter: more than a stack holds comes as several; a modifier of an entry, of a pool, of the table, in that
    // order.
    EXPECT_EQ(c.drops("{pools:[{rolls:1,entries:[{type:item,name:ender_pearl,modifier:{type:set_count,count:20}}]}]}"),
              "ender_pearl*16 ender_pearl*4");
    EXPECT_EQ(
        c.drops("{modifier:{type:set_count,count:1,add:true},pools:[{rolls:1,modifier:{type:set_count,count:3},entries:[{type:"
                "item,name:stone,modifier:{type:set_count,count:9}}]}]}"),
        "stone*4");
    EXPECT_EQ(c.drops("{pools:[{rolls:1," + no + ",entries:[{type:item,name:stone}]}]}"), "");
    EXPECT_EQ(c.drops("{pools:[{rolls:1,entries:[{type:empty}]}]}"), "");
    EXPECT_EQ(c.drops("{pools:[{rolls:1,entries:[{type:loot_table,value:'blocks/dirt'}]}]}"), "dirt*1");
    EXPECT_EQ(
        c.drops("{pools:[{rolls:1,entries:[{type:loot_table,value:{pools:[{rolls:2,entries:[{type:item,name:clay}]}]}}]}]}"),
        "clay*1 clay*1");
    // "rolls + Mth.floor(bonusRolls * luck)"
    const std::string bonus = "{pools:[{rolls:1,bonus_rolls:1.5,entries:[{type:item,name:stone}]}]}";
    EXPECT_EQ(c.drops(bonus), "stone*1");
    c.ctx.luck = 2.0f;
    EXPECT_EQ(c.drops(bonus), "stone*1 stone*1 stone*1 stone*1");
}

// Whatever a line says, it comes to an end: a table that names itself, and one that rolls for ever.
TEST(LootTables, ComeToAnEnd) {
    Case c;
    EXPECT_FALSE(c.drops("{pools:[{rolls:2000000000,entries:[{type:item,name:stone}]}]}").empty());
    EXPECT_TRUE(c.ctx.spent());

    Case round;
    round.level.library = std::make_shared<packs::Library>();
    auto table = std::make_shared<LootTable>();
    std::string why;
    nbt::Doc doc;
    const std::vector<u8> tag =
        tag_of("{pools:[{rolls:1,entries:[{type:item,name:stone}]},{rolls:1,entries:[{type:loot_table,value:'a:b'}]}]}");
    ASSERT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    ASSERT_TRUE(read_loot_table(doc.root(), *table, why)) << why;
    const auto loot = loot_of_packs();
    put(loot->tables, "a:b", table);
    round.level.library->loot = loot;
    EXPECT_EQ(round.drops("a:b"), "stone*1");
    std::vector<std::string> problems;
    EXPECT_FALSE(loot_problems(*round.level.library, problems));  // vanilla takes no such pack
    EXPECT_FALSE(problems.empty());
}

// A pack's file of each kind, as its reader makes it.
template <class T, class Read>
std::shared_ptr<const T> file(const std::string& text, Read&& read) {
    auto made = std::make_shared<T>();
    std::string why;
    nbt::Doc doc;
    const std::vector<u8> tag = tag_of(text);
    EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone) << text;
    EXPECT_TRUE(read(doc.root(), *made, why)) << text << ": " << why;
    return made;
}
std::string numbered(usize i) {
    const std::string n = std::to_string(i);
    return "p:" + std::string(6 - n.size(), '0') + n;
}
// `n` files of each kind, each of which names the next `times` times over; the last draws.
std::shared_ptr<packs::Library> fanned(usize n, usize times) {
    const auto all = loot_of_packs();
    for (usize i = 0; i < n; ++i) {
        std::string next, entries;
        for (usize k = 0; k < times; ++k) {
            next += (k ? ",\"" : "\"") + numbered(i + 1) + "\"";
            entries += std::string(k ? "," : "") + "{rolls:1,entries:[{type:loot_table,value:\"" + numbered(i + 1) + "\"}]}";
        }
        const bool last = i + 1 == n;
        const std::string id = numbered(i);
        put(all->predicates, id,
            file<LootCondition>(last ? "{type:random_chance,chance:2f}" : "{type:all_of,terms:[" + next + "]}",
                                [](auto t, auto& o, auto& w) { return read_loot_condition(t, o, w); }));
        put(all->ints, id,
            file<LootNumber>(last ? "{type:uniform,min:0,max:1}" : "{type:max,inputs:[" + next + "]}",
                             [](auto t, auto& o, auto& w) { return read_loot_number(t, true, o, w); }));
        put(all->modifiers, id,
            file<ItemModifier>(last ? "{type:set_count,count:{type:uniform,min:1,max:2}}" : "[" + next + "]",
                               [](auto t, auto& o, auto& w) { return read_item_modifier(t, o, w); }));
        put(all->slot_sources, id, file<SlotSource>(last ? "{type:empty}" : "[" + next + "]", [](auto t, auto& o, auto& w) {
                return read_slot_source(t, o, w);
            }));
        put(all->tables, id,
            file<LootTable>(
                last ? "{pools:[{rolls:{type:uniform,min:1,max:2},entries:[{type:empty}]}]}" : "{pools:[" + entries + "]}",
                [](auto t, auto& o, auto& w) { return read_loot_table(t, o, w); }));
    }
    auto library = std::make_shared<packs::Library>();
    library->loot = all;
    return library;
}

// Four small files say what takes days: each names the next a thousand times. It comes to an end after as much as a line may cost
// - counted in what was done, not by a clock -, and no such pack is taken.
TEST(LootWork, NamesThatFanOutComeToAnEnd) {
    const auto wide = fanned(4, 1000), narrow = fanned(5, 3);
    const auto asked = [](const std::shared_ptr<packs::Library>& packs, u32 kind, bool& spent) {
        LootWorld level;
        level.library = packs;
        u64 draws = 0;
        LootContext ctx{level,
                        {&draws, [](void* n, i32) { return ++*static_cast<u64*>(n), 0; },
                         [](void* n) { return ++*static_cast<u64*>(n), 0.5f; }}};
        const std::string first = numbered(0);
        std::vector<ItemStack> out;
        switch (kind) {
            case 0: holds(*named_condition(packs.get(), first), ctx); break;
            case 1: int_of(*named_number(packs.get(), first, true), ctx); break;
            case 2: modified(*named_modifier(packs.get(), first), of("stone"), ctx); break;
            case 3: random_items(*named_loot_table(packs.get(), first), ctx, out); break;
            default: {
                SlotOwners owners;
                owners.packs = packs.get(), owners.work = level.work;
                SlotCollection(*named_slot_source(packs.get(), first), owners).copies(out);
            }
        }
        spent = ctx.spent();
        return draws;
    };
    for (u32 kind = 0; kind < 5; ++kind) {
        bool spent = false;
        EXPECT_LT(asked(wide, kind, spent), static_cast<u64>(kWorkOfALine)) << kind;
        EXPECT_TRUE(spent) << kind;
        const u64 draws = asked(narrow, kind, spent);  // (3 to the fourth: each of them drawn, and none too many)
        EXPECT_FALSE(spent) << kind;
        if (kind < 4) {
            EXPECT_EQ(draws, 81u) << kind;
        }
    }
    std::vector<std::string> problems;
    EXPECT_TRUE(loot_problems(*narrow, problems));
    EXPECT_EQ(problems, std::vector<std::string>{});
    EXPECT_FALSE(loot_problems(*wide, problems));
    EXPECT_EQ(problems.size(), 5u);  // (one of each kind: what names what is too much is not said to be so again)
}

// VanillaRegistries.validateLootData (26.4): a table may ask for what its type gives, and the packs are not taken where one asks
// for more - by itself, by what it names, or as one of the jar's that names what a pack has another of. A condition that asks for
// more is only never so.
TEST(LootWork, WhatATableAsksForItsTypeHasToGive) {
    const auto problems_of = [](std::initializer_list<std::pair<const char*, const char*>> tables, const char* number = nullptr) {
        const auto all = loot_of_packs();
        const auto read_table = [](auto t, auto& o, auto& w) { return read_loot_table(t, o, w); };
        for (const auto& [id, text] : tables) put(all->tables, id, file<LootTable>(text, read_table));
        if (number)
            put(all->modifiers, "a:more",
                file<ItemModifier>(number, [](auto t, auto& o, auto& w) { return read_item_modifier(t, o, w); }));
        all->tables_changed = tables_changed_by(*all);
        packs::Library library;
        library.loot = all;
        std::vector<std::string> problems;
        const bool taken = loot_problems(library, problems);
        EXPECT_EQ(taken, problems.empty());
        return problems;
    };
    const auto says = [](const std::vector<std::string>& all, std::string_view who, std::string_view what) {
        return all.size() == 1 && all[0].starts_with(who) && all[0].find(what) != std::string::npos;
    };
#define FORTUNE "{type:apply_bonus,enchantment:fortune,formula:ore_drops}"
#define COAL "pools:[{rolls:1,entries:[{type:item,name:coal,modifier:" FORTUNE "}]}]"
    EXPECT_TRUE(problems_of({{"a:block", "{type:block," COAL "}"}, {"a:any", "{" COAL "}"}, {"a:all", "{type:generic," COAL "}"}})
                    .empty());
    EXPECT_TRUE(problems_of({{"a:none", "{type:'x:none'," COAL "}"}}).empty());  // (lenientOptionalFieldOf: as good as no type)
    EXPECT_TRUE(says(problems_of({{"a:chest", "{type:chest," COAL "}"}}), "a:chest (minecraft:loot_table)", "minecraft:tool"));
    // By a name: a table of a chest that gives what a block does; a modifier, which by itself may ask for anything.
    EXPECT_TRUE(says(problems_of({{"a:block", "{type:block," COAL "}"},
                                  {"a:chest", "{type:chest,pools:[{rolls:1,entries:[{type:loot_table,value:'a:block'}]}]}"}}),
                     "a:chest", "a:block"));
    EXPECT_TRUE(
        says(problems_of({{"a:chest", "{type:chest,pools:[{rolls:1,entries:[{type:item,name:coal,modifier:'a:more'}]}]}"},
                          {"a:block", "{type:block,pools:[{rolls:1,entries:[{type:item,name:coal,modifier:'a:more'}]}]}"}},
                         FORTUNE),
             "a:chest", "a:more"));
    // One of the jar's, by another in the place of what it names: nobody has killed anything where one fishes. (A guardian's
    // names it, too, and there somebody has.)
    const std::vector<std::string> jars =
        problems_of({{"minecraft:gameplay/fishing/fish",
                      "{type:entity,pools:[{rolls:1,entries:[{type:item,"
                      "name:cod,modifier:{type:enchanted_count_increase,enchantment:looting,count:1}}]}]}"}});
    EXPECT_TRUE(says(jars, "minecraft:gameplay/fishing (", "minecraft:attacking_entity")) << testing::PrintToString(jars);
    // What is never so is no mistake, nor what hangs on it.
    EXPECT_TRUE(problems_of({{"a:chest",
                              "{type:chest,pools:[{condition:{type:match_tool},rolls:1,entries:[{type:item,name:coal,"
                              "modifier:" FORTUNE "}]},{rolls:1,entries:[{type:item,name:coal,modifier:{type:apply_bonus,"
                              "enchantment:fortune,formula:ore_drops,condition:{type:killed_by_player}}}]}]}"}})
                    .empty());
#undef COAL
#undef FORTUNE
    // As the jar has them all of its tables are right.
    for (u32 i = 0; i < jar_table_count(); ++i) {
        const LootTable* const table = jar_table(i);
        ASSERT_NE(table, nullptr) << jar_table_name(i);
        const u32 allowed = loot_key::allowed(plain_loot_name(table->type));
        EXPECT_NE(allowed, ~0u) << jar_table_name(i) << " is of the type " << table->type;
        LootValidation asks(allowed, nullptr);
        asks(*table);
        EXPECT_TRUE(asks.good()) << jar_table_name(i) << ": " << asks.why();
    }
}

// A pack may have a quarter of a million files, and each may name the next: that is gone through on no stack of ours.
TEST(LootWork, AChainOfNamesIsAsLongAsItLikes) {
    packs::Library all;
    const auto loot = loot_of_packs();
    all.loot = loot;
    constexpr usize kMany = 100000;  // (each a condition by a name: a line has 262 144)
    for (usize i = 0; i < kMany; ++i) {
        auto c = std::make_shared<LootCondition>();
        if (i + 1 < kMany) c->kind = LootCondition::kNamed, c->name = numbered(i + 1);
        put(loot->predicates, numbered(i), std::move(c));
    }
    std::vector<std::string> problems;
    EXPECT_TRUE(loot_problems(all, problems)) << problems.size();
    auto back = std::make_shared<LootCondition>();
    back->kind = LootCondition::kNamed, back->name = numbered(0);
    loot->predicates.all.back().what = std::move(back);
    EXPECT_FALSE(loot_problems(all, problems));
    EXPECT_EQ(problems.size(), 1u);
}

// Whatever is done is paid for: what a function writes, by how long what it writes it to is; each stack that is made; and all
// that one line asks, of whomever, out of one purse.
TEST(LootWork, IsPaidForWhereItIsDone) {
    const auto cost = [](std::string_view modifier, const ItemStack& stack) {
        cmd::Value how;
        std::string why;
        EXPECT_TRUE(read(modifier, cmd::Type::kLootModifier, how, why)) << why;
        LootWorld level;
        Script script;
        LootContext ctx{level, script.draws()};
        modified(*how.modifier, stack, ctx);
        return kWorkOfALine - level.own.left;
    };
    const std::string page(60000, 'a');
    const ItemStack plain = of("stone"), heavy = of("stone[custom_data={a:\"" + page + "\"}]");
    const i64 light = cost("{type:set_components,components:{damage:1}}", plain);
    EXPECT_GE(light, cost::kDress);
    EXPECT_LT(light, 100);
    EXPECT_GE(cost("{type:set_components,components:{damage:1}}", heavy), 60000 / 16);
    EXPECT_GE(cost("{type:set_custom_data,tag:{b:\"" + page + "\"}}", plain), 60000 / 16);
    EXPECT_EQ(cost("{type:set_count,count:3}", heavy), 1);  // (which writes nothing)
    // 65 536 stacks for one roll are as many to pay for: four rolls of them are more than a line has.
    Case c;
    const std::string many = "{pools:[{rolls:%,entries:[{type:item,name:stone,modifier:{type:set_count,count:4194304}}]}]}";
    const auto rolls = [&](const char* n) { return std::string(many).replace(many.find('%'), 1, n); };
    c.drops(rolls("1"));
    EXPECT_FALSE(c.ctx.spent());
    EXPECT_LT(c.level.own.left, kWorkOfALine - 65536);
    // ...and what is put into a box is made as well.
    Case box;
    box.drops(
        "{pools:[{rolls:9,entries:[{type:item,name:chest,modifier:{type:set_contents,component:container,entries:[{type:item,"
        "name:"
        "stone,modifier:{type:set_count,count:4194304}}]}}]}]}");
    EXPECT_TRUE(box.ctx.spent());
    // Two who are asked by one line have one purse: the level has it, whoever's context it is.
    LootWorld level;
    LootWork line{1000};
    level.work = &line;
    Script script;
    LootContext one{level, script.draws()}, other{level, script.draws()};
    cmd::Value draws;
    std::string why;
    ASSERT_TRUE(read("{type:int_value_check,value:{type:binomial,n:1500,p:0.5f},test:0}", cmd::Type::kLootPredicate, draws, why))
        << why;
    holds(*draws.condition, one);
    EXPECT_FALSE(one.spent());
    holds(*draws.condition, other);
    EXPECT_TRUE(other.spent());
    EXPECT_EQ(level.own.left, kWorkOfALine);
}

// A pack's table in the place of one of the jar's: that one is another, and so is whatever names it; nothing else.
TEST(JarLoot, KnowsWhichTablesAPackChanges) {
    EXPECT_TRUE(tables_changed_by(*packs::Loot::none()).empty());
    packs::Loot packs = *loot_of_packs();
    EXPECT_TRUE(tables_changed_by(packs).empty());
    put(packs.tables, "a:b", std::make_shared<LootTable>());
    EXPECT_TRUE(tables_changed_by(packs).empty());
    put(packs.tables, "minecraft:gameplay/fishing/junk", std::make_shared<LootTable>());
    const std::vector<bool> changed = tables_changed_by(packs);
    ASSERT_EQ(changed.size(), jar_table_count());
    EXPECT_TRUE(changed[jar_table_named("minecraft:gameplay/fishing/junk")]);
    EXPECT_TRUE(changed[jar_table_named("minecraft:gameplay/fishing")]);
    EXPECT_FALSE(changed[jar_table_named("minecraft:gameplay/fishing/fish")]);
    EXPECT_FALSE(changed[jar_table_named("minecraft:blocks/stone")]);
    packs = *loot_of_packs();
    put(packs.predicates, "minecraft:tool/can_silk_touch", std::make_shared<LootCondition>());
    EXPECT_TRUE(tables_changed_by(packs)[jar_table_named("minecraft:blocks/stone")]);
    EXPECT_FALSE(tables_changed_by(packs)[jar_table_named("minecraft:blocks/dirt")]);
    // ...and so it is where a filter has taken it away.
    packs = *loot_of_packs();
    std::erase_if(packs.tables.all, [](const auto& e) { return e.id == "minecraft:gameplay/fishing/fish"; });
    EXPECT_TRUE(tables_changed_by(packs)[jar_table_named("minecraft:gameplay/fishing/fish")]);
    EXPECT_TRUE(tables_changed_by(packs)[jar_table_named("minecraft:gameplay/fishing")]);
    EXPECT_FALSE(tables_changed_by(packs)[jar_table_named("minecraft:gameplay/fishing/junk")]);
}

// What an item burns for is a number with a name, which asks a condition with a name: with either another, the program's table is
// asked no more, and the item says what its component names - as a stack does that has one of its own.
TEST(JarLoot, KnowsWhichNumbersOfItemsAPackChanges) {
    EXPECT_EQ(own_numbers_changed_by(*packs::Loot::none()), 0);
    packs::Loot packs = *loot_of_packs();
    EXPECT_EQ(own_numbers_changed_by(packs), 0);
    put(packs.ints, "a:cooking/time_coal", std::make_shared<LootNumber>());
    EXPECT_EQ(own_numbers_changed_by(packs), 0);
    put(packs.ints, "minecraft:cooking/time_coal", std::make_shared<LootNumber>());
    EXPECT_EQ(own_numbers_changed_by(packs), item::kFuelNumbers);
    packs = *loot_of_packs();
    put(packs.predicates, "minecraft:block/fast_cooking", std::make_shared<LootCondition>());
    EXPECT_EQ(own_numbers_changed_by(packs), item::kFuelNumbers);
    packs = *loot_of_packs();
    put(packs.floats, "minecraft:brewing/speed_default", std::make_shared<LootNumber>());
    EXPECT_EQ(own_numbers_changed_by(packs), item::kBrewingNumbers);
    packs = *loot_of_packs();
    std::erase_if(packs.ints.all, [](const auto& e) { return e.id == "minecraft:compostable/low"; });
    EXPECT_EQ(own_numbers_changed_by(packs), item::kCompostNumbers);

    using item::ItemStack;
    const ItemStack coal(proto::gen::item::kCoal, 1), powder(proto::gen::item::kBlazePowder, 1),
        seeds(proto::gen::item::kWheatSeeds, 1), stone(proto::gen::item::kStone, 1);
    item::Resolvable one, other;
    EXPECT_FALSE(item::said_fuel(coal, one, other) || item::said_brewing_fuel(powder, one, other) ||
                 item::said_compostable(seeds, one));
    item::t_own_numbers = item::kFuelNumbers | item::kBrewingNumbers | item::kCompostNumbers;
    ASSERT_TRUE(item::said_fuel(coal, one, other));
    EXPECT_EQ(one.name, "minecraft:cooking/time_coal");
    EXPECT_EQ(other.name, "minecraft:cooking/speed_default");
    ASSERT_TRUE(item::said_brewing_fuel(powder, one, other));
    EXPECT_EQ(one.name, "minecraft:brewing/uses_default");
    ASSERT_TRUE(item::said_compostable(seeds, one));
    EXPECT_EQ(one.name, "minecraft:compostable/low");
    EXPECT_FALSE(item::said_fuel(stone, one, other) || item::said_brewing_fuel(coal, one, other) ||
                 item::said_compostable(stone, one) || item::said_fuel(ItemStack(), one, other));
    item::t_own_numbers = item::kCompostNumbers;
    EXPECT_FALSE(item::said_fuel(coal, one, other));
    item::t_own_numbers = 0;
}

// ---------------------------------------------------------------------------- numbers

TEST(LootNumbers, OfInts) {
    Case c;
    // (To a line a bare number is a name: an identifier may be of digits, and is what the argument looks for first.)
    EXPECT_EQ(c.whole("7"), "Can't find element 'minecraft:7' in registry 'minecraft:context_int_provider' @1");
    EXPECT_EQ(c.whole("+7"), "7");
    EXPECT_EQ(c.whole("{type:constant,value:7}"), "7");
    EXPECT_EQ(c.whole("{type:constant,value:-3}"), "-3");
    c.script.ints = {2};
    EXPECT_EQ(c.whole("{type:uniform,min:2,max:5}"), "4");
    c.script = {{}, {0.4f, 0.6f, 0.1f}};
    EXPECT_EQ(c.whole("{type:binomial,n:3,p:0.5}"), "2");
    EXPECT_EQ(c.whole("{type:abs,input:-4}"), "4");
    EXPECT_EQ(c.whole("{type:abs,input:-2147483648}"), "Overflow to represent absolute value of Integer.MIN_VALUE");
    EXPECT_EQ(c.whole("{type:negate,input:4}"), "-4");
    EXPECT_EQ(c.whole("{type:add,inputs:[1,2,3]}"), "6");
    EXPECT_EQ(c.whole("{type:add,inputs:[2147483647,1]}"), "Value 2147483648 can't be safely converted to int");
    EXPECT_EQ(c.whole("{type:mul,inputs:[2,3,4]}"), "24");
    EXPECT_EQ(c.whole("{type:avg,inputs:[1,2,4]}"), "2");
    EXPECT_EQ(c.whole("{type:avg,inputs:[]}"), "/ by zero");
    EXPECT_EQ(c.whole("{type:max,inputs:[1,9,4]}"), "9");
    EXPECT_EQ(c.whole("{type:min,inputs:[]}"), "2147483647");
    EXPECT_EQ(c.whole("{type:sub,left:1,right:9}"), "-8");
    EXPECT_EQ(c.whole("{type:sub,left:-2147483648,right:1}"), "integer overflow");
    EXPECT_EQ(c.whole("{type:div,left:-7,right:2}"), "-3");
    EXPECT_EQ(c.whole("{type:floor_div,left:-7,right:2}"), "-4");
    EXPECT_EQ(c.whole("{type:mod,left:-7,right:2}"), "-1");
    EXPECT_EQ(c.whole("{type:floor_mod,left:-7,right:2}"), "1");
    EXPECT_EQ(c.whole("{type:div,left:1,right:0}"), "/ by zero");
    EXPECT_EQ(c.whole("{type:pow,base:-3,exponent:3}"), "-27");
    EXPECT_EQ(c.whole("{type:pow,base:0,exponent:0}"), "Result of 0 to the power of 0 is undefined");
    EXPECT_EQ(c.whole("{type:pow,base:10,exponent:10}"), "integer overflow");
    EXPECT_EQ(c.whole("{type:from_float,input:3.9}"), "3");
    EXPECT_EQ(c.whole("{type:conditional,condition:{type:killed_by_player},on_true:1,on_false:2}"), "2");
    EXPECT_EQ(c.whole("{type:number_dispatcher,cases:[{condition:{type:killed_by_player},value:1},{condition:{type:survives_"
                      "explosion},value:5}],default:9}"),
              "5");
    c.script = {{3}, {}};  // of 1 + 4: the second
    EXPECT_EQ(c.whole("{type:weighted_list,distribution:[{data:10,weight:1},{data:20,weight:4}]}"), "20");
}

TEST(LootNumbers, OfFloats) {
    Case c;
    EXPECT_EQ(c.part("{type:constant,value:0.5}"), 0.5f);
    c.script.floats = {0.25f};
    EXPECT_EQ(c.part("{type:uniform,min:2,max:6}"), 3.0f);
    EXPECT_EQ(c.part("{type:length,inputs:[3,4]}"), 5.0f);
    EXPECT_EQ(c.part("{type:sqrt,input:9}"), 3.0f);
    EXPECT_EQ(c.part("{type:round,input:-2.5}"), -2.0f);  // Math.round: a half upwards
    EXPECT_EQ(c.part("{type:truncate,input:-2.7}"), -2.0f);
    EXPECT_EQ(c.part("{type:floor,input:-2.2}"), -3.0f);
    EXPECT_EQ(c.part("{type:ceil,input:2.2}"), 3.0f);
    EXPECT_EQ(c.part("{type:ceil,input:3000000000.0f}"), 2147483648.0f);  // "(int) Math.ceil((double) v)": the most an int is
    EXPECT_EQ(c.part("{type:from_int,input:{type:add,inputs:[1,2]}}"), 3.0f);
    EXPECT_EQ(c.part("{type:cos,input:0}"), 1.0f);
    EXPECT_TRUE(std::isinf(c.part("{type:div,left:1,right:0}")));
    EXPECT_TRUE(std::isnan(c.part("{type:mod,left:1,right:0}")));
}

TEST(LootNumbers, OutOfScoresAndStorages) {
    Case c;
    c.level.all[3].score_name = "Steve";
    c.level.scores = {{"Steve coins", 12}, {"#bank coins", 90}};
    c.level.storages = {{"minecraft:shop", "{price:{now:7b},all:[1,2]}"}};
    c.ctx.of(LootTarget::kThis) = 3;
    EXPECT_EQ(c.whole("{type:score,target:this,score:coins}"), "12");
    EXPECT_EQ(c.whole("{type:score,target:{type:fixed,name:'#bank'},score:coins}"), "90");
    EXPECT_EQ(c.whole("{type:score,target:attacker,score:coins,fallback:5}"), "5");
    EXPECT_EQ(c.whole("{type:score,target:this,score:nonsense}"), "0");
    EXPECT_EQ(c.whole("{type:storage,storage:shop,path:price.now}"), "7");
    EXPECT_EQ(c.whole("{type:storage,storage:shop,path:'all[]',fallback:4}"), "4");  // two of them: no number
    EXPECT_EQ(c.whole("{type:storage,storage:shop,path:'all[1]'}"), "2");
    EXPECT_EQ(c.whole("{type:storage,storage:nowhere,path:a}"), "0");
}

// ---------------------------------------------------------------------------- conditions

TEST(LootConditions, OfTheLevel) {
    Case c;
    EXPECT_TRUE(c.holds("{type:weather_check}"));
    EXPECT_FALSE(c.holds("{type:weather_check,raining:true}"));
    c.level.rain = true;
    EXPECT_TRUE(c.holds("{type:weather_check,raining:true,thundering:false}"));
    c.level.time = 24000 * 3 + 100;
    EXPECT_TRUE(c.holds("{type:time_check,clock:overworld,period:24000,value:{min:0,max:200}}"));
    EXPECT_FALSE(c.holds("{type:time_check,clock:overworld,value:{max:200}}"));
    EXPECT_FALSE(c.holds("{type:location_check}"));  // no ORIGIN
    c.ctx.has_origin = true, c.ctx.origin[1] = 64.5;
    EXPECT_TRUE(c.holds("{type:location_check}"));
    EXPECT_TRUE(c.holds("{type:location_check,predicate:{position:{y:{min:64,max:65}}}}"));
    EXPECT_FALSE(c.holds("{type:location_check,offsetY:1,predicate:{position:{y:{min:64,max:65}}}}"));
    EXPECT_TRUE(c.holds("{type:location_check,predicate:{dimension:overworld}}"));
    EXPECT_FALSE(c.holds("{type:location_check,predicate:{dimension:the_nether}}"));
    c.level.light_here = 9;
    EXPECT_TRUE(c.holds("{type:location_check,predicate:{light:{light:{min:9}}}}"));
    c.level.blocks[0] = proto::gen::block::kStone;
    EXPECT_TRUE(c.holds("{type:location_check,predicate:{block:{blocks:stone}}}"));
    EXPECT_FALSE(c.holds("{type:location_check,predicate:{block:{blocks:['dirt','sand']}}}"));
    // FluidPredicate: a fluid is its source and its flow both, and says which by its properties; none has no properties.
    const auto fluid = [&](const std::string& predicate) {
        return c.holds("{type:location_check,predicate:{fluid:" + predicate + "}}");
    };
    EXPECT_TRUE(fluid("{}") && fluid("{fluids:empty}") && !fluid("{fluids:water}") && !fluid("{state:{source:'false'}}"));
    c.level.blocks[0] = proto::gen::block::kWater;
    EXPECT_TRUE(fluid("{fluids:water}") && fluid("{fluids:water,state:{source:'true',level:'8'}}"));
    EXPECT_FALSE(fluid("{fluids:lava}") || fluid("{state:{source:'false'}}") || fluid("{state:{falling:'false'}}"));
    c.level.blocks[0] = static_cast<world::BlockState>(proto::gen::block::kWater + 6);  // two of eight, and it flows
    EXPECT_TRUE(fluid("{fluids:water}") && fluid("{state:{source:'false',level:{min:'2',max:'2'}}}"));
    EXPECT_FALSE(fluid("{fluids:water,state:{source:'true'}}") || fluid("{state:{level:{min:'3'}}}"));
    EXPECT_TRUE(c.holds("{type:int_value_check,value:4,test:{min:3}}"));
    EXPECT_FALSE(c.holds("{type:int_value_check,value:4,test:5}"));
    EXPECT_TRUE(c.holds("{type:float_value_check,value:0.5,test:{min:0.5,max:0.5}}"));
}

TEST(LootConditions, OfABlockAndATool) {
    Case c;
    EXPECT_FALSE(c.holds("{type:match_block,blocks:oak_log}"));
    c.ctx.has_state = true, c.ctx.state = proto::gen::block::kOakLog;
    EXPECT_TRUE(c.holds("{type:match_block,blocks:oak_log}"));
    EXPECT_TRUE(c.holds("{type:match_block,blocks:'#logs',state:{axis:y}}"));
    EXPECT_FALSE(c.holds("{type:match_block,blocks:'#logs',state:{axis:x}}"));
    EXPECT_FALSE(c.holds("{type:match_block,nbt:{a:1}}"));
    // A range goes by compareTo, and a Direction's is its ordinal: down, up, north, south, west, east.
    const u32 barrel = world::block_of(proto::gen::block::kBarrel);
    std::string between;
    for (u32 i = 0; i < world::block_info(barrel).state_count; ++i) {
        c.ctx.state = static_cast<world::BlockState>(world::block_info(barrel).first_state + i);
        const world::BlockProperty facing = world::block_property(barrel, 0);
        ASSERT_EQ(facing.name, "facing");
        const std::string is(facing.values[i / facing.stride % facing.values.size()]);
        if (c.holds("{type:match_block,state:{facing:{min:north,max:west}}}") && between.find(is) == std::string::npos)
            between += is + " ";
    }
    EXPECT_EQ(between, "north south west ");
    c.ctx.state = proto::gen::block::kOakLog;
    c.level.block_nbt = "{a:1,b:2}", c.ctx.has_entity = true;
    EXPECT_TRUE(c.holds("{type:match_block,nbt:{a:1}}"));
    EXPECT_FALSE(c.holds("{type:match_tool}"));
    const ItemStack tool = of("diamond_sword[damage=5,enchantments={sharpness:2}]");
    c.ctx.tool = &tool;
    EXPECT_TRUE(c.holds("{type:match_tool}"));
    EXPECT_TRUE(c.holds("{type:match_tool,predicate:{items:'#swords',predicates:{damage:{damage:{min:5}}}}}"));
    EXPECT_TRUE(c.holds("{type:match_tool,predicate:{predicates:{enchantments:[{enchantments:sharpness,levels:2}]}}}"));
    EXPECT_FALSE(c.holds("{type:match_tool,predicate:{predicates:{enchantments:[{enchantments:sharpness,levels:{min:3}}]}}}"));
    // table_bonus: the chance of the tool's level, or of the last there is
    c.script = {{}, {0.4f, 0.4f}};
    EXPECT_TRUE(c.holds("{type:table_bonus,enchantment:sharpness,chances:[0.0,0.1,0.5]}"));
    EXPECT_FALSE(c.holds("{type:table_bonus,enchantment:fortune,chances:[0.1,0.9]}"));
}

TEST(LootConditions, OfSomebody) {
    Case c;
    const auto is = [&](const std::string& predicate) {
        return c.holds("{type:entity_properties,entity:this,predicate:" + predicate + "}");
    };
    EXPECT_FALSE(is("{}"));  // nobody is nothing
    LootWorld::One& cow = c.level.all[1];
    cow.type = et::kCow;
    cow.flags.living = true, cow.flags.on_ground = true;
    cow.at[0] = 3.0;
    cow.ticks = 40, cow.team = "red", cow.tags = {"mine"};
    cow.tag = "{Health:10.0f,Tags:['mine']}";
    cow.score_name = "cow";
    c.ctx.of(LootTarget::kThis) = 1;
    c.ctx.has_origin = true;
    EXPECT_TRUE(is("{}"));
    EXPECT_TRUE(is("{entity_type:cow}"));
    EXPECT_FALSE(is("{entity_type:'#undead'}"));
    EXPECT_TRUE(is("{flags:{is_on_ground:true,is_on_fire:false}}"));
    EXPECT_FALSE(is("{flags:{is_baby:true}}"));
    EXPECT_TRUE(is("{distance:{x:{min:2.5}}}"));  // from the ORIGIN
    EXPECT_FALSE(is("{distance:{absolute:{max:2}}}"));
    EXPECT_TRUE(is("{periodic_tick:20}"));
    EXPECT_FALSE(is("{periodic_tick:7}"));
    EXPECT_TRUE(is("{team:red}"));
    EXPECT_FALSE(is("{team:blue}"));
    EXPECT_TRUE(is("{nbt:{Health:10.0f}}"));
    EXPECT_FALSE(is("{nbt:{Health:9.0f}}"));
    EXPECT_FALSE(is("{effects:{speed:{}}}"));
    cow.effects.push_back({0, 1, 200, false, true});  // speed II
    EXPECT_TRUE(is("{effects:{speed:{amplifier:1,duration:{min:100}}}}"));
    EXPECT_FALSE(is("{equipment:{head:{items:carved_pumpkin}}}"));
    cow.worn[item::equip::kHead] = of("carved_pumpkin");
    EXPECT_TRUE(is("{equipment:{head:{items:carved_pumpkin}}}"));
    c.level.all[2].type = et::kPlayer, c.level.all[2].is_player = true;
    c.level.all[2].player.level = 30, c.level.all[2].player.mode = 1;
    cow.passengers = {2};
    EXPECT_TRUE(is("{passenger:{entity_type:player}}"));
    EXPECT_FALSE(is("{vehicle:{}}"));
    EXPECT_FALSE(is("{'type_specific/player':{level:30}}"));
    c.ctx.of(LootTarget::kThis) = 2;
    EXPECT_TRUE(is("{'type_specific/player':{level:30,gamemode:['creative']}}"));
    EXPECT_FALSE(is("{'type_specific/player':{gamemode:['survival']}}"));

    c.ctx.of(LootTarget::kThis) = 1;
    c.level.scores = {{"cow coins", 4}};
    EXPECT_TRUE(c.holds("{type:entity_scores,entity:this,scores:{coins:{min:3}}}"));
    EXPECT_FALSE(c.holds("{type:entity_scores,entity:this,scores:{coins:3}}"));
    EXPECT_FALSE(c.holds("{type:entity_scores,entity:this,scores:{gems:{min:0}}}"));
    EXPECT_FALSE(c.holds("{type:killed_by_player}"));
    c.ctx.of(LootTarget::kAttackingPlayer) = 2;
    EXPECT_TRUE(c.holds("{type:killed_by_player}"));
}

// ---------------------------------------------------------------------------- an item predicate in a line

// "ok" and how far it was read, and of which stacks it holds; or what is wrong, and where.
std::string predicate(std::string_view text, const std::vector<ItemStack>& stacks = {}) {
    cmd::ItemArg arg;
    cmd::Error err;
    u32 cursor = 0;
    if (!cmd::parse_item(text, cursor, true, arg, err)) return err.message.plain() + " @" + std::to_string(err.cursor);
    std::string out = "ok " + std::to_string(cursor);
    if (!stacks.empty()) out += " ";
    for (const ItemStack& s : stacks) out += arg.test(s) ? '+' : '-';
    return out;
}

TEST(ItemPredicates, AreOfAnItemATagOrAnything) {
    const std::vector<ItemStack> all{of("stone"), of("oak_planks", 5), of("diamond_sword[damage=3]")};
    EXPECT_EQ(predicate("stone", all), "ok 5 +--");
    EXPECT_EQ(predicate("#planks 3", all), "ok 7 -+-");
    EXPECT_EQ(predicate("*", all), "ok 1 +++");
    EXPECT_EQ(predicate("*[]", all), "ok 3 +++");
    EXPECT_EQ(predicate("stone 3", all), "ok 5 +--");
    EXPECT_EQ(predicate("nonsense"), "Unknown item 'minecraft:nonsense' @8");
    EXPECT_EQ(predicate("#nonsense"), "Unknown item tag 'minecraft:nonsense' @9");
}

TEST(ItemPredicates, AskOfComponents) {
    const std::vector<ItemStack> all{of("stone"), of("oak_planks", 5), of("diamond_sword[damage=3]"),
                                     of("diamond_sword[custom_data={a:1,b:2},enchantments={sharpness:2}]")};
    EXPECT_EQ(predicate("*[damage=3]", all), "ok 11 --+-");
    EXPECT_EQ(predicate("*[damage]", all), "ok 9 --++");  // a sword has one that is nought
    EXPECT_EQ(predicate("*[!damage]", all), "ok 10 ++--");
    EXPECT_EQ(predicate("*[count~{min:2}]", all), "ok 16 -+--");
    EXPECT_EQ(predicate("*[count=1]", all), "ok 10 +-++");
    EXPECT_EQ(predicate("*[count]", all), "ok 8 ++++");
    EXPECT_EQ(predicate("*[custom_data~{a:1}]", all), "ok 20 ---+");
    EXPECT_EQ(predicate("*[custom_data={a:1}]", all), "ok 20 ----");  // all of it, or nothing
    EXPECT_EQ(predicate("*[enchantments~[{enchantments:sharpness}]]", all), "ok 42 ---+");
    EXPECT_EQ(predicate("*[damage=3|count~{min:2},!max_damage|damage]", all), "ok 44 -++-");
    EXPECT_EQ(predicate("*[ damage = 3 , count ]", all), "ok 23 --+-");
    // A component by its own name behind '~': that it is there (createComponentExistencePredicate).
    EXPECT_EQ(predicate("*[max_damage~{}]", all), "ok 16 --++");
}

TEST(ItemPredicates, SayWhatIsWrongFurthestAlong) {
    EXPECT_EQ(predicate("*[nonsense=3]"), "Unknown item component 'minecraft:nonsense' @10");
    EXPECT_EQ(predicate("*[damage"), "Expected literal = @8");
    EXPECT_EQ(predicate("*[damage=3"), "Expected literal | @10");
    EXPECT_EQ(predicate("*[damage=3,"), "Invalid ID @11");
    EXPECT_EQ(predicate("*[damage=-1]").substr(0, 38), "Malformed 'minecraft:damage' component");
    EXPECT_EQ(predicate("*[count~x]").substr(0, 37), "Malformed 'minecraft:count' predicate");
}

TEST(SlotNames, OneSlotIsAnArgument) {
    const auto slot = [](std::string_view text) {
        cmd::Error err;
        u32 cursor = 0;
        i32 n = -1;
        if (!cmd::parse_slot(text, cursor, n, err)) return err.message.plain() + " @" + std::to_string(err.cursor);
        return std::to_string(n) + " " + std::to_string(cursor);
    };
    EXPECT_EQ(slot("container.5 loot"), "5 11");
    EXPECT_EQ(slot("weapon"), "98 6");
    EXPECT_EQ(slot("container.*"), "Only single slots allowed: got 'container.*' @11");
    EXPECT_EQ(slot("nonsense"), "Unknown slot 'nonsense' @8");
}

}  // namespace
