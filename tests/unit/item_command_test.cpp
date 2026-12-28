// SPDX-License-Identifier: GPL-3.0-or-later
// What `/item` is told and what it makes of it, without a game: the names of slots and their numbers (SlotRanges), a slot source
// and a loot modifier as they are typed (SlotSourceArgument, ResourceOrIdArgument), which slots a source means and what is put
// into them (SlotCollection, ItemProvider), what a modifier makes of a stack. Every expectation is worked out by hand from
// the 26.3 jar; whose slots there are, and the command itself, is tests/integration/scenarios/item_command.py's and
// command_probe.py's (part `item`).
#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

#include "item/codec.hpp"
#include "item/slot_range.hpp"
#include "loot_world.hpp"
#include "nbt/snbt.hpp"
#include "server/commands/command.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/slot_source.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace {

using namespace server;
using item::ItemStack;
namespace it = proto::gen::item;
namespace comp = proto::gen::component;

// A stack in words: "stone*3", with its patch as a tag behind it, where it has one.
std::string told(const ItemStack& s) {
    if (s.empty()) return "-";
    std::string out(world::item_name(s.item()).substr(10));
    out += "*" + std::to_string(s.count());
    if (!s.patch()) return out;
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    item::patch_to_nbt(s.patch(), w);
    w.end_compound();
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({tag.data, tag.len}), nbt::Error::kNone);
    nbt::print_snbt(doc.root(), out);
    return out;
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

// What the modifier makes of the stack - or what is wrong with it.
std::string made(std::string_view modifier, const ItemStack& s, Script script = {}, bool raining = false) {
    cmd::Value how;
    cmd::Error err;
    u32 cursor = 0;
    if (!cmd::parse_loot(modifier, cursor, nullptr, cmd::Type::kLootModifier, how, err))
        return err.message.plain() + " @" + std::to_string(err.cursor);
    EXPECT_EQ(cursor, modifier.size());
    LootWorld level;
    level.rain = raining;
    LootContext ctx{level, script.draws()};
    return told(modified(*how.modifier, s, ctx));
}

// ---------------------------------------------------------------------------- names

TEST(SlotNames, AreTheJarsAndStandForItsNumbers) {
    const auto slots = [](std::string_view name) {
        const item::SlotRange* r = item::slot_range(name);
        return r ? r->slots : std::vector<i32>{-1};
    };
    using V = std::vector<i32>;
    EXPECT_EQ(item::slot_ranges().size(), 165u);
    EXPECT_EQ(slots("contents"), V{0});
    EXPECT_EQ(slots("container.53"), V{53});
    EXPECT_EQ(slots("container.54"), V{-1});
    EXPECT_EQ(slots("container.*").size(), 54u);
    EXPECT_EQ(slots("hotbar.8"), V{8});
    EXPECT_EQ(slots("inventory.0"), V{9});  // behind the hotbar
    EXPECT_EQ(slots("inventory.26"), V{35});
    EXPECT_EQ(slots("enderchest.26"), V{226});
    EXPECT_EQ(slots("mob.inventory.7"), V{307});
    EXPECT_EQ(slots("horse.0"), V{500});
    EXPECT_EQ(slots("horse.14"), V{514});
    EXPECT_EQ(slots("horse.chest"), V{499});
    EXPECT_EQ(slots("player.cursor"), V{499});
    EXPECT_EQ(slots("player.crafting.*"), (V{500, 501, 502, 503}));
    EXPECT_EQ(slots("weapon"), V{98});
    EXPECT_EQ(slots("weapon.*"), (V{98, 99}));
    EXPECT_EQ(slots("armor.*"), (V{103, 102, 101, 100, 105}));  // the head first
    EXPECT_EQ(slots("saddle"), V{106});
    EXPECT_EQ(slots("armor"), V{-1});
    EXPECT_EQ(slots(""), V{-1});
    EXPECT_EQ(slots("Weapon"), V{-1});
    // LivingEntity.getEquipmentSlot(int), and back; 104 is between them, and nobody's.
    for (u32 slot = 0; slot < item::equip::kCount; ++slot)
        EXPECT_EQ(item::equipment_of_number(item::number_of_equipment(slot)), slot);
    EXPECT_EQ(item::equipment_of_number(104), item::kNoEquipSlot);
    EXPECT_EQ(item::equipment_of_number(97), item::kNoEquipSlot);
}

// ---------------------------------------------------------------------------- what is typed

TEST(SlotSources, AreANameOrWrittenOut) {
    const auto read = [](std::string_view text) {
        std::string name;
        std::shared_ptr<const SlotSource> source;
        cmd::Error err;
        u32 cursor = 0;
        if (!cmd::parse_slot_source(text, cursor, nullptr, name, source, err))
            return err.message.plain() + " @" + std::to_string(err.cursor);
        return "ok " + std::to_string(cursor) + " " + name;
    };
    EXPECT_EQ(read("weapon.* with"), "ok 8 weapon.*");
    EXPECT_EQ(read("{type:empty} from"), "ok 12 ");
    EXPECT_EQ(read(R"({type:"minecraft:slot_range",slots:"container.3"})"), "ok 49 ");
    EXPECT_EQ(read(R"([{type:slot_range,slots:"weapon"},{type:empty}])"), "ok 47 ");
    EXPECT_EQ(read(R"({type:group,terms:[{type:slot_range,source:this,slots:weapon}]})"), "ok 63 ");
    // A name that is none of the slots' is one of a data pack's: none has any. (The cursor is behind it.)
    EXPECT_EQ(read("container.54 with"), "Can't find element 'minecraft:container.54' in registry 'minecraft:slot_source' @12");
    EXPECT_EQ(read("my:pack"), "Can't find element 'my:pack' in registry 'minecraft:slot_source' @7");
    // Written out, and wrong: said in words of our own, behind the tag.
    EXPECT_EQ(read("{type:slot_range}"), "Failed to parse structure: No key slots @17");
    EXPECT_EQ(read(R"({type:slot_range,slots:"armor"})"), "Failed to parse structure: Unknown slots 'armor' @31");
    EXPECT_EQ(read("{type:limit_slots,limit:0,slot_source:{type:empty}}"),
              "Failed to parse structure: Value must be positive: limit @51");
    EXPECT_EQ(read("{type:contents,component:damage,slot_source:{type:empty}}"),
              "Failed to parse structure: No items in component 'damage' @57");
    EXPECT_EQ(read("{}"), "Failed to parse structure: No key type @2");
    EXPECT_EQ(read("[[{type:empty}]]"), "Failed to parse structure: Not a slot source @16");  // (a list is no element of one)
}

TEST(SlotSources, TheCommandsTreeNamesThem) {
    cmd::Registry r;
    r.add("item replace entity <target:entities> <slots:slot_source> with <item:item> [<count:int(1,99)>]", cmd::kGamemasters,
          [](cmd::Invocation&) { return 1; });
    r.add("item modify entity <target:entities> <slots:slot_source> <modifier:loot_modifier>", cmd::kGamemasters,
          [](cmd::Invocation&) { return 1; });
    const auto read = [&](std::string_view line) {
        cmd::Parsed p;
        r.parse(line, cmd::kGamemasters, p);
        return p.run ? "ok" : p.error.message.plain() + " @" + std::to_string(p.error.cursor);
    };
    EXPECT_EQ(read("item replace entity @s weapon.mainhand with stone 99"), "ok");
    EXPECT_EQ(read("item replace entity @s weapon with stone 100"), "Integer must not be more than 99: found 100 @41");
    EXPECT_EQ(read("item modify entity @s weapon {type:discard}"), "ok");
    EXPECT_EQ(read("item modify entity @s weapon foo"),
              "Can't find element 'minecraft:foo' in registry 'minecraft:item_modifier' @32");
    // SlotSourceArgument.listSuggestions: the names, by any part of them.
    cmd::Registry::Suggestions s;
    r.suggest("item replace entity @s weapon.", cmd::kGamemasters, nullptr, nullptr, s);
    EXPECT_EQ(s.texts, (std::vector<std::string>{"weapon.*", "weapon.mainhand", "weapon.offhand"}));
    r.suggest("item replace entity @s curs", cmd::kGamemasters, nullptr, nullptr, s);
    EXPECT_EQ(s.texts, std::vector<std::string>{"player.cursor"});
    EXPECT_EQ(s.start, 23u);
}

// ---------------------------------------------------------------------------- the slots a source means

// Somebody with the slots 0 to n - 1, of which `stiff` takes nothing but a stone.
struct Holder final : SlotHolder {
    std::vector<ItemStack> held;
    i32 stiff = -1;
    explicit Holder(std::vector<ItemStack> with) : held(std::move(with)) {}
    bool has(i32 n) override { return n >= 0 && static_cast<usize>(n) < held.size(); }
    ItemStack get(i32 n) override { return held[static_cast<usize>(n)]; }
    bool set(i32 n, ItemStack s) override {
        if (n == stiff && s.item() != it::kStone) return false;
        held[static_cast<usize>(n)] = std::move(s);
        return true;
    }
    bool changed_within(i32 n, ItemStack s) override {
        if (n == stiff) return false;
        held[static_cast<usize>(n)] = std::move(s);
        return true;
    }
};

std::shared_ptr<const SlotSource> source(std::string_view text) {
    std::string name;
    std::shared_ptr<const SlotSource> out;
    cmd::Error err;
    u32 cursor = 0;
    EXPECT_TRUE(cmd::parse_slot_source(text, cursor, nullptr, name, out, err)) << text << ": " << err.message.plain();
    return out;
}

// The stacks put in: "how many took one / how many were meant: what lies there now".
std::string put(Holder& h, std::string_view where, ItemProvider::Kind kind, std::vector<ItemStack> items) {
    const auto s = source(where);
    ItemProvider p{kind, std::move(items)};
    i32 selected = 0;
    const i32 n = SlotCollection(*s, h, nullptr).replace(p, selected);
    return std::to_string(n) + "/" + std::to_string(selected) + ": " + told(h.held);
}

TEST(SlotCollections, AreFilledOnceOverAndOverOrToTheEnd) {
    const auto four = [] { return Holder({of("dirt"), {}, of("dirt"), {}}); };
    const std::vector<ItemStack> two = {of("stone"), of("apple")};
    Holder h = four();
    EXPECT_EQ(put(h, "container.*", ItemProvider::kOnce, two), "2/2: stone*1 apple*1 dirt*1 -");
    h = four();
    EXPECT_EQ(put(h, "container.*", ItemProvider::kCycle, two), "4/4: stone*1 apple*1 stone*1 apple*1");
    h = four();
    EXPECT_EQ(put(h, "container.*", ItemProvider::kOrEmpty, two), "4/4: stone*1 apple*1 - -");
    // A slot that does not take its stack has had it: the next one is the next slot's.
    h = four(), h.stiff = 0;
    EXPECT_EQ(put(h, "container.*", ItemProvider::kOnce, {of("apple"), of("stone")}), "1/2: dirt*1 stone*1 dirt*1 -");
    // None of its slots: nothing is meant, which is told from what is not taken.
    h = four();
    EXPECT_EQ(put(h, "weapon", ItemProvider::kOnce, two), "0/0: dirt*1 - dirt*1 -");
    // Nothing to put in: no slot is asked.
    EXPECT_EQ(put(h, "container.*", ItemProvider::kCycle, {}), "0/0: dirt*1 - dirt*1 -");
}

TEST(SlotCollections, AreFilteredLimitedAndPutTogether) {
    const auto four = [] { return Holder({of("dirt"), {}, of("stone", 5), of("dirt", 7)}); };
    Holder h = four();
    const std::string all = R"({type:slot_range,slots:"container.*"})";
    EXPECT_EQ(put(h, "{type:filtered,item_filter:{items:dirt},slot_source:" + all + "}", ItemProvider::kCycle, {of("apple")}),
              "2/2: apple*1 - stone*5 apple*1");
    h = four();
    EXPECT_EQ(put(h, "{type:filtered,item_filter:{items:[dirt,stone],count:{min:5,max:6}},slot_source:" + all + "}",
                  ItemProvider::kCycle, {of("apple")}),
              "1/1: dirt*1 - apple*1 dirt*7");
    h = four();
    EXPECT_EQ(put(h, "{type:filtered,item_filter:{items:air},slot_source:" + all + "}", ItemProvider::kCycle, {of("apple")}),
              "1/1: dirt*1 apple*1 stone*5 dirt*7");
    h = four();
    EXPECT_EQ(put(h, "{type:limit_slots,limit:2,slot_source:" + all + "}", ItemProvider::kCycle, {of("apple")}),
              "2/2: apple*1 apple*1 stone*5 dirt*7");
    // ...so many as come to it, whatever is asked of them behind that (LimitingSelector); of a filter before it, those it lets
    // by.
    h = four();
    EXPECT_EQ(put(h, "{type:filtered,item_filter:{items:stone},slot_source:{type:limit_slots,limit:2,slot_source:" + all + "}}",
                  ItemProvider::kCycle, {of("apple")}),
              "0/0: dirt*1 - stone*5 dirt*7");
    EXPECT_EQ(put(h, "{type:limit_slots,limit:1,slot_source:{type:filtered,item_filter:{items:stone},slot_source:" + all + "}}",
                  ItemProvider::kCycle, {of("apple")}),
              "1/1: dirt*1 - apple*1 dirt*7");
    // A group's terms go one after another, a slot as often as it is named; a limit counts what comes to it and nothing else.
    h = four();
    EXPECT_EQ(put(h, R"([{type:slot_range,slots:"container.3"},{type:limit_slots,limit:2,slot_source:)" + all + "}]",
                  ItemProvider::kOnce, {of("apple"), of("stone"), of("stone")}),
              "3/3: stone*1 stone*1 stone*5 apple*1");
    // The slots of whoever runs the line, where nobody does: none. (Nor are there any of an attacker's.)
    EXPECT_EQ(put(h, R"({type:slot_range,source:this,slots:"container.0"})", ItemProvider::kOnce, {of("apple")}).substr(0, 3),
              "0/0");
    EXPECT_EQ(put(h, R"({type:slot_range,source:attacker,slots:"container.0"})", ItemProvider::kOnce, {of("apple")}).substr(0, 3),
              "0/0");
}

TEST(SlotCollections, ReachIntoStacks) {
    // A shulker box with a hole in it: its places are slots, the empty one too, and it grows by what is put in behind them.
    const std::string_view kBox = R"(shulker_box[container=[{slot:0,item:{id:dirt}},{slot:2,item:{id:dirt,count:2}}]])";
    const std::string in = R"({type:contents,component:container,slot_source:{type:slot_range,slots:"container.*"}})";
    Holder h({of(kBox)});
    std::vector<ItemStack> copies;
    const auto from = source(in);
    SlotCollection(*from, h, nullptr).copies(copies);
    EXPECT_EQ(told(copies), "dirt*1 - dirt*2");
    EXPECT_EQ(put(h, in, ItemProvider::kOnce, {of("stone"), of("stone"), of("stone"), of("apple")}).substr(0, 5), "4/4: ");
    copies.clear();
    SlotCollection(*from, h, nullptr).copies(copies);
    EXPECT_EQ(told(copies), "stone*1 stone*1 stone*1 apple*1");
    // Emptied, what it holds is nothing - and not so many places of nothing.
    put(h, in, ItemProvider::kOnce, {{}, {}, {}, {}});
    copies.clear();
    SlotCollection(*from, h, nullptr).copies(copies);
    EXPECT_TRUE(copies.empty());

    // A bundle takes a stack's worth, and what is the same in it is one stack.
    const std::string bundle = R"({type:contents,component:bundle_contents,slot_source:{type:slot_range,slots:"container.0"}})";
    Holder b({of(R"(bundle[bundle_contents=[{id:dirt,count:60}]])")});
    EXPECT_EQ(put(b, bundle, ItemProvider::kOnce, {of("stone", 8)}).substr(0, 3), "1/1");  // (in the place of the dirt)
    EXPECT_EQ(told(b.held), R"(bundle*1{"minecraft:bundle_contents":[{count:8,id:"minecraft:stone"}]})");
    b.held[0] = of(R"(bundle[bundle_contents=[{id:dirt,count:60}]])");
    EXPECT_EQ(put(b, bundle, ItemProvider::kCycle, {of("dirt", 32)}).substr(0, 3), "2/2");  // (full: no more is asked)
    EXPECT_EQ(told(b.held), R"(bundle*1{"minecraft:bundle_contents":[{count:64,id:"minecraft:dirt"}]})");
    // One that is not full is asked for more, and takes no part of what is too much for it.
    b.held[0] = of(R"(bundle[bundle_contents=[{id:dirt,count:60}]])");
    EXPECT_EQ(put(b, bundle, ItemProvider::kCycle, {of("stone", 40)}).substr(0, 3), "1/2");
    EXPECT_EQ(told(b.held), R"(bundle*1{"minecraft:bundle_contents":[{count:40,id:"minecraft:stone"}]})");
}

// What is not kept is not counted: more than a stack may hold here (item::kMaxPatchBytes), and what its holder does not take.
TEST(SlotCollections, WhatDoesNotGoIntoAStackIsNotCounted) {
    const std::string in = R"({type:contents,component:charged_projectiles,slot_source:{type:slot_range,slots:"container.*"}})";
    Holder h({of("crossbow")});
    h.stiff = 0;
    EXPECT_EQ(put(h, in, ItemProvider::kOnce, {of("arrow")}), "0/1: crossbow*1");
    h.stiff = -1;
    // A thousand and twenty-four places, and a stack of sixty kilobytes for each: none of it goes in, and no more than a mebibyte
    // of the sixty is put together to find that out.
    const ItemStack heavy = of("stone[custom_data={a:'" + std::string(60000, 'x') + "'}]");
    ASSERT_FALSE(heavy.empty());
    EXPECT_EQ(put(h, in, ItemProvider::kCycle, {heavy}), "0/1024: crossbow*1");
    EXPECT_EQ(put(h, in, ItemProvider::kOnce, {heavy, heavy, heavy}).substr(0, 3), "3/3");
}

TEST(SlotCollections, AreModifiedWhereTheyLie) {
    const std::shared_ptr<const SlotSource> all = source("container.*");
    Holder h({of("dirt"), {}, of("stone", 5)});
    h.stiff = 0;
    i32 selected = 0;
    // An empty slot is asked as well, and takes the nothing that is made of nothing; one that does not take what was made of its
    // stack is meant, and not counted.
    const i32 n =
        SlotCollection(*all, h, nullptr).modify([](const ItemStack& s) { return ItemStack(it::kApple, s.count()); }, selected);
    EXPECT_EQ(n, 2);
    EXPECT_EQ(selected, 3);
    EXPECT_EQ(told(h.held), "dirt*1 - apple*5");
}

// ---------------------------------------------------------------------------- modifiers

TEST(ItemModifiers, CountAndGoOnFromThere) {
    const ItemStack stone = of("stone", 10);
    EXPECT_EQ(made("{type:set_count,count:3}", stone), "stone*3");
    EXPECT_EQ(made("{type:set_count,count:3,add:true}", stone), "stone*13");
    EXPECT_EQ(made("{type:set_count,count:1000}", stone), "stone*64");
    EXPECT_EQ(made("{type:set_count,count:2}", of("diamond_sword")), "diamond_sword*1");
    EXPECT_EQ(made("{type:set_count,count:0}", stone), "-");
    // It is cut at the end alone, and what is none can be counted back.
    EXPECT_EQ(made("[{type:set_count,count:1000},{type:set_count,count:-990,add:true}]", stone), "stone*10");
    EXPECT_EQ(made("[{type:set_count,count:-4},{type:set_count,count:5,add:true}]", stone), "stone*5");
    EXPECT_EQ(made("{type:limit_count,limit:{min:2,max:4}}", stone), "stone*4");
    EXPECT_EQ(made("{type:limit_count,limit:{min:12}}", stone), "stone*12");
    EXPECT_EQ(made("{type:limit_count,limit:{min:10,max:3}}", of("stone", 5)),
              "stone*10");  // ends that cross: the lower one (IntLimit)
    EXPECT_EQ(made("{type:set_count,count:{type:constant,value:7}}", stone), "stone*7");
    EXPECT_EQ(made("{type:set_count,count:{type:uniform,min:2,max:5}}", stone, {{3}, {}}), "stone*5");
    EXPECT_EQ(made("{type:set_count,count:{type:binomial,n:4,p:0.5f}}", stone, {{}, {0.1f, 0.6f, 0.2f, 0.9f}}), "stone*2");
    EXPECT_EQ(made("{type:set_count,count:2147483647,add:true}", stone), "-");  // (an int, which wraps)
    EXPECT_EQ(made("{type:discard}", stone), "-");
    EXPECT_EQ(made("{type:set_count,count:5}", {}), "-");
    EXPECT_EQ(made("[]", stone), "stone*10");
}

// ContextFloatProvider.getFloat and ContextIntProvider.getInt: what is no finite number is nought, and so is what asks for it.
TEST(ItemModifiers, WhatIsNoFiniteNumberIsNought) {
    EXPECT_EQ(made("{type:set_damage,damage:1e39d}", of("diamond_sword")), R"(diamond_sword*1{"minecraft:damage":1561})");
    EXPECT_EQ(made("{type:set_count,count:{type:binomial,n:5,p:1e39d}}", of("stone", 9)), "-");
    EXPECT_EQ(made("{type:set_count,add:true,count:{type:uniform,min:3,max:{type:binomial,n:5,p:1e39d}}}", of("stone", 9)),
              "stone*9");  // (the whole of it, not that term)
    EXPECT_EQ(made("{type:discard,condition:{type:random_chance,chance:1e39d}}", of("stone")), "stone*1");
    // ...asked of the whole: from less than nought to more than any number is no finite one, whatever is drawn.
    EXPECT_EQ(made("{type:discard,condition:{type:random_chance,chance:{type:uniform,min:-3e38f,max:3e38f}}}", of("stone"),
                   {{}, {0.9f, 0.1f}}),
              "stone*1");
    // The bare numbers of a table are no providers.
    EXPECT_EQ(made("{type:discard,condition:{type:table_bonus,enchantment:fortune,chances:[1e39d]}}", of("stone"), {{}, {0.99f}}),
              "-");
}

// Whoever types a line sends it with every letter: what it costs to read is its length, however deep it goes. (Each of these
// would take twice as long for every level, if what lies in it were looked at twice.)
TEST(ItemModifiers, AreReadInTheTimeTheirLengthTakes) {
    const auto nested = [](std::string_view before, std::string_view middle, std::string_view behind, usize levels) {
        std::string s;
        for (usize i = 0; i < levels; ++i) s += before;
        s += middle;
        for (usize i = 0; i < levels; ++i) s += behind;
        return s;
    };
    const ItemStack stone = of("stone", 5);
    const auto count = [&](const std::string& n) { return made("{type:set_count,count:" + n + "}", stone); };
    EXPECT_EQ(count(nested("{type:uniform,max:1,min:", "1", "}", 120)), "stone*1");
    EXPECT_EQ(count(nested("{type:uniform,min:1,max:", "1", "}", 120)), "stone*1");
    EXPECT_EQ(count(nested("{type:binomial,p:2.0,n:", "3", "}", 120)), "stone*3");
    EXPECT_EQ(made("{type:set_damage,damage:" + nested("{type:uniform,max:1,min:", "1", "}", 120) + "}", of("diamond_sword")),
              "diamond_sword*1");
    EXPECT_EQ(made("{type:discard,condition:" + nested("{type:inverted,term:", "{type:killed_by_player}", "}", 119) + "}", stone),
              "-");
    EXPECT_EQ(made(nested("{type:sequence,functions:", "{type:discard}", "}", 120), stone), "-");
    EXPECT_EQ(made(nested("{type:filtered,item_filter:{},on_pass:", "{type:discard}", "}", 120), stone), "-");
    // Deeper than any pack goes is refused, not gone into.
    const std::string deep = "Failed to parse structure: It is nested deeper than this server reads";
    EXPECT_EQ(made(nested("{type:sequence,functions:", "{type:discard}", "}", 128), stone).substr(0, deep.size()), deep);
    EXPECT_EQ(count(nested("{type:uniform,max:1,min:", "1", "}", 400)).substr(0, deep.size()), deep);
    std::string name;
    std::shared_ptr<const SlotSource> where;
    cmd::Error err;
    u32 cursor = 0;
    EXPECT_TRUE(cmd::parse_slot_source(nested("{type:limit_slots,limit:1,slot_source:", "{type:empty}", "}", 120), cursor,
                                       nullptr, name, where, err));
    cursor = 0;
    EXPECT_FALSE(cmd::parse_slot_source(nested("{type:limit_slots,limit:1,slot_source:", "{type:empty}", "}", 128), cursor,
                                        nullptr, name, where, err));
}

// However much a modifier would draw, it comes to an end: what is behind it is not drawn, and who asked is told.
TEST(ItemModifiers, DrawNoMoreThanALineMay) {
    const auto spent = [](std::string_view modifier, const ItemStack& stack, u32 times) {
        cmd::Value how;
        cmd::Error err;
        u32 cursor = 0;
        EXPECT_TRUE(cmd::parse_loot(modifier, cursor, nullptr, cmd::Type::kLootModifier, how, err)) << err.message.plain();
        LootWorld level;
        Script script;
        LootContext ctx{level, script.draws()};
        for (u32 i = 0; i < times; ++i) modified(*how.modifier, stack, ctx);
        return ctx.spent();
    };
    const std::string_view kMany = "{type:set_count,count:{type:binomial,n:{type:uniform,min:60000,max:60000},p:0.5}}";
    EXPECT_FALSE(spent(kMany, of("stone"), 8));
    EXPECT_TRUE(spent(kMany, of("stone"), 9));  // two draws are one's worth, and a line has 262 144
    EXPECT_FALSE(spent("{type:set_count,count:9}", of("stone"), 1000));
}

// A map is of a scale from 0 to 4, wherever its number comes from: `128 * (1 << 25)` is nought, and something is divided by it.
TEST(ItemModifiers, AMapIsOfAScaleThereIs) {
    const auto read = [](std::string_view more) {
        cmd::Value how;
        cmd::Error err;
        u32 cursor = 0;
        const std::string text = "{type:exploration_map,destination:mansion" + std::string(more) + "}";
        EXPECT_TRUE(cmd::parse_loot(text, cursor, nullptr, cmd::Type::kLootModifier, how, err)) << err.message.plain();
        return how.modifier->map;
    };
    EXPECT_EQ(read("").zoom, 2);
    EXPECT_EQ(read(",zoom:4").zoom, 4);
    EXPECT_EQ(read(",zoom:25").zoom, 4);
    EXPECT_EQ(read(",zoom:-1").zoom, 0);
    EXPECT_EQ(read(",zoom:200").zoom, 0);  // (a byte: -56)
    EXPECT_EQ(read("").radius, 50);
    EXPECT_EQ(read(",search_radius:2147483647").radius, 100);
    EXPECT_EQ(read(",search_radius:-1").radius, -1);
}

// "isEmpty() ? ... : ..." is asked by who reads a stack, and by five of the functions. Every other draws what it draws and
// sets what it sets, whatever the count: a stack that had none, and is given one, has it all.
TEST(ItemModifiers, OfAStackThatHasNoCountDrawAndSetAllTheSame) {
    const ItemStack stone = of("stone", 3);
    EXPECT_EQ(made(R"([{type:set_count,count:0},{type:set_name,name:"x"},{type:set_count,count:1}])", stone),
              R"(stone*1{"minecraft:custom_name":"x"})");
    // What was on it is not seen while it has no count: the lore is begun anew.
    EXPECT_EQ(made(R"([{type:set_count,count:0},{type:set_lore,mode:append,lore:["b"]},{type:set_count,count:1}])",
                   of(R"(stone[lore=["a"]])")),
              R"(stone*1{"minecraft:lore":["b"]})");
    // nextInt(5), of a bottle there is none of; the count is the draw behind it.
    const std::string two =
        "[{type:set_count,count:0},{type:set_ominous_bottle_amplifier,amplifier:{type:uniform,min:0,max:4}},"
        "{type:set_count,count:{type:uniform,min:1,max:9}}]";
    EXPECT_EQ(made(two, of("ominous_bottle"), {{3, 6}, {}}), R"(ominous_bottle*7{"minecraft:ominous_bottle_amplifier":3})");
    EXPECT_EQ(made("[{type:set_count,count:0},{type:enchant_randomly,options:[sharpness],only_compatible:false},{type:set_count,"
                   "count:{type:uniform,min:1,max:9}}]",
                   stone, {{0, 1, 4}, {}}),
              "stone*5");  // (which enchantment, which level, and then the count)
    // Those that ask first do nothing: no table is rolled for what lies in a box that is none.
    EXPECT_EQ(
        made("[{type:set_count,count:0},{type:set_contents,component:container,entries:[{type:item,name:dirt,modifier:{type:"
             "set_count,count:{type:uniform,min:1,max:9}}}]},{type:set_count,count:{type:uniform,min:1,max:9}}]",
             stone, {{4}, {}}),
        "stone*5");
    // No enchantments to add to: no level is asked for ("if (oldEnchantments == null) return").
    EXPECT_EQ(made("[{type:set_count,count:0},{type:set_enchantments,enchantments:{sharpness:{type:uniform,min:1,max:5}}},{type:"
                   "set_count,count:{type:uniform,min:1,max:9}}]",
                   stone, {{4}, {}}),
              "stone*5");
}

TEST(ItemModifiers, AreOnCondition) {
    const ItemStack stone = of("stone");
    const auto on = [&](const std::string& condition, Script script = {}, bool raining = false) {
        return made("{type:set_count,count:2,condition:" + condition + "}", stone, std::move(script), raining) == "stone*2";
    };
    EXPECT_FALSE(on("{type:random_chance,chance:0.5}", {{}, {0.7f}}));
    EXPECT_TRUE(on("{type:random_chance,chance:0.5}", {{}, {0.2f}}));
    EXPECT_TRUE(on("{type:survives_explosion}"));
    EXPECT_FALSE(on("{type:killed_by_player}"));
    EXPECT_TRUE(on("{type:inverted,term:{type:killed_by_player}}"));
    EXPECT_FALSE(on("{type:all_of,terms:[{type:survives_explosion},{type:killed_by_player}]}"));
    EXPECT_TRUE(on("{type:any_of,terms:[{type:killed_by_player},{type:survives_explosion}]}"));
    EXPECT_FALSE(on("{type:any_of,terms:[]}"));
    EXPECT_TRUE(on("{type:all_of,terms:[]}"));
    EXPECT_FALSE(on("{type:weather_check,raining:true}"));
    EXPECT_TRUE(on("{type:weather_check,raining:true}", {}, true));
    EXPECT_FALSE(on(R"("tool/can_shear")"));
}

TEST(ItemModifiers, SetWhatAStackIs) {
    const ItemStack stone = of("stone", 3);
    EXPECT_EQ(made("{type:set_item,item:diamond}", of(R"(stone[custom_name="x"])", 3)),
              R"(diamond*3{"minecraft:custom_name":"x"})");
    EXPECT_EQ(made("{type:furnace_smelt}", of("raw_iron", 5)), "iron_ingot*5");
    EXPECT_EQ(made("{type:furnace_smelt,use_input_count:false}", of("raw_iron", 5)), "iron_ingot*1");
    EXPECT_EQ(made("{type:furnace_smelt}", of("diamond", 5)), "diamond*5");  // nothing cooks it
    EXPECT_EQ(made(R"({type:set_name,name:"y"})", stone), R"(stone*3{"minecraft:custom_name":"y"})");
    EXPECT_EQ(made(R"({type:set_name,name:"y",target:item_name})", stone), R"(stone*3{"minecraft:item_name":"y"})");
    // A sword has 1561 uses: a quarter of them left is three quarters used, and a quarter more is half.
    EXPECT_EQ(made("{type:set_damage,damage:0.25}", of("diamond_sword")), R"(diamond_sword*1{"minecraft:damage":1170})");
    EXPECT_EQ(made("{type:set_damage,damage:0.25,add:1b}", of("diamond_sword[damage=1170]")),
              R"(diamond_sword*1{"minecraft:damage":779})");
    EXPECT_EQ(made("{type:set_damage,damage:9}", of("diamond_sword[damage=1170]")), "diamond_sword*1");
    EXPECT_EQ(made("{type:set_damage,damage:0}", stone), "stone*3");
    EXPECT_EQ(made(R"({type:set_custom_data,tag:{a:{y:2}}})", of("stone[custom_data={a:{x:1},b:3}]")),
              R"(stone*1{"minecraft:custom_data":{a:{x:1,y:2},b:3}})");
    EXPECT_EQ(made(R"({type:set_custom_data,tag:"{c:4}"})", stone), R"(stone*3{"minecraft:custom_data":{c:4}})");
    EXPECT_EQ(made(R"({type:set_components,components:{damage:4,"!unbreakable":{}}})", of("diamond_sword[unbreakable={}]")),
              R"(diamond_sword*1{"minecraft:damage":4})");
    // What a stack may not be is not made of it (applyComponentsAndValidate): three to a stack that takes one.
    EXPECT_EQ(made("{type:set_components,components:{max_stack_size:1}}", stone), "stone*3");
    EXPECT_EQ(made("{type:set_potion,id:swiftness}", of("potion")),
              R"(potion*1{"minecraft:potion_contents":{potion:"minecraft:swiftness"}})");
    EXPECT_EQ(made("{type:set_ominous_bottle_amplifier,amplifier:9}", of("ominous_bottle")),
              R"(ominous_bottle*1{"minecraft:ominous_bottle_amplifier":4})");
    EXPECT_EQ(made("{type:toggle_tooltips,toggles:{damage:false}}", stone),
              R"(stone*3{"minecraft:tooltip_display":{hidden_components:["minecraft:damage"]}})");
}

TEST(ItemModifiers, Enchant) {
    EXPECT_EQ(made("{type:set_enchantments,enchantments:{sharpness:3}}", of("diamond_sword")),
              R"(diamond_sword*1{"minecraft:enchantments":{"minecraft:sharpness":3}})");
    const ItemStack sharp = of(R"(diamond_sword[enchantments={sharpness:3}])");
    EXPECT_EQ(made("{type:set_enchantments,enchantments:{sharpness:2},add:true}", sharp),
              R"(diamond_sword*1{"minecraft:enchantments":{"minecraft:sharpness":5}})");
    EXPECT_EQ(made("{type:set_enchantments,enchantments:{sharpness:0}}", sharp), "diamond_sword*1");
    EXPECT_EQ(made("{type:set_enchantments,enchantments:{sharpness:1}}", of("book", 3)),
              R"(enchanted_book*1{"minecraft:stored_enchantments":{"minecraft:sharpness":1}})");
    // One of those that go on it (a sword takes no power), and a level up to its highest: the second of five.
    EXPECT_EQ(made("{type:enchant_randomly,options:[power,sharpness]}", of("diamond_sword"), {{0, 1}, {}}),
              R"(diamond_sword*1{"minecraft:enchantments":{"minecraft:sharpness":2}})");
    EXPECT_EQ(made("{type:enchant_randomly,options:power}", of("diamond_sword")), "diamond_sword*1");
    EXPECT_EQ(made("{type:enchant_with_levels,levels:0,options:unbreaking}", of("diamond_sword"), {{0, 0, 0, 49}, {0.5f, 0.5f}}),
              "diamond_sword*1");
}

TEST(ItemModifiers, WriteLore) {
    const ItemStack two = of(R"(stone[lore=["a","b"]])");
    const auto lore = [&](const std::string& mode) { return made(R"({type:set_lore,lore:["x"],)" + mode + "}", two); };
    const auto is = [](std::string_view lines) { return "stone*1{\"minecraft:lore\":[" + std::string(lines) + "]}"; };
    EXPECT_EQ(lore("mode:replace_all"), is(R"("x")"));
    EXPECT_EQ(lore("mode:append"), is(R"("a","b","x")"));
    EXPECT_EQ(lore("mode:insert"), is(R"("x","a","b")"));
    EXPECT_EQ(lore("mode:insert,offset:3"), is(R"("a","b")"));  // out of bounds: as it was
    EXPECT_EQ(lore("mode:replace_section,offset:1"), is(R"("a","x")"));
    EXPECT_EQ(lore("mode:replace_section,size:2"), is(R"("x")"));
    EXPECT_EQ(lore("mode:replace_section,size:0"), is(R"("x","a","b")"));
}

TEST(ItemModifiers, AskAFilterAndLookIntoAStack) {
    const std::string f =
        "{type:filtered,item_filter:{items:'#planks',count:{min:2}},on_pass:{type:discard},on_fail:{type:set_count,count:9}}";
    EXPECT_EQ(made(f, of("oak_planks", 2)), "-");
    EXPECT_EQ(made(f, of("oak_planks", 1)), "oak_planks*9");
    EXPECT_EQ(made(f, of("stone", 5)), "stone*9");
    EXPECT_EQ(made("{type:filtered,item_filter:{components:{damage:4}},on_pass:{type:discard}}", of("diamond_sword[damage=4]")),
              "-");
    EXPECT_EQ(made("{type:filtered,item_filter:{components:{damage:0}},on_fail:{type:discard}}", of("diamond_sword")),
              "diamond_sword*1");
    EXPECT_EQ(made("{type:modify_contents,component:container,modifier:{type:set_count,count:100}}",
                   of(R"(shulker_box[container=[{slot:1,item:{id:dirt}}]])")),
              R"(shulker_box*1{"minecraft:container":[{item:{count:64,id:"minecraft:dirt"},slot:1}]})");
    EXPECT_EQ(made("{type:modify_contents,component:container,modifier:{type:discard}}", of("stone")), "stone*1");
}

TEST(ItemModifiers, WhatIsNotReadIsRefusedByItsName) {
    const ItemStack stone = of("stone");
    const auto refused = [&](std::string_view modifier) {
        const std::string got = made(modifier, stone);
        const std::string_view begins = "Failed to parse structure: ";
        return got.starts_with(begins) ? got.substr(begins.size(), got.rfind(" @") - begins.size()) : "taken: " + got;
    };
    EXPECT_EQ(refused("{type:set_count,count:{type:score}}"), "No key target");
    EXPECT_EQ(refused("{type:set_count,count:{type:environment_attribute}}"), "No key attribute");
    EXPECT_EQ(refused("{type:set_count,count:{type:environment_attribute,attribute:\"visual/sun_angle\"}}"),
              "minecraft:visual/sun_angle cannot be converted to an integer");
    EXPECT_EQ(refused("{type:set_count}"), "No key count");
    EXPECT_EQ(refused("{count:1}"), "No key type");
    EXPECT_EQ(refused("7b"), "taken: Can't find element 'minecraft:7b' in registry 'minecraft:item_modifier' @2");
    EXPECT_EQ(refused("{type:discard,condition:{type:environment_attribute_check}}"), "No key attribute");
    EXPECT_EQ(refused("{type:discard,condition:{type:environment_attribute_check,attribute:\"gameplay/monsters_burn\"}}"),
              "No key value");
    EXPECT_EQ(refused("{type:discard,condition:{type:environment_attribute_check,attribute:\"gameplay/monsters_burn\",value:x}}"),
              "Not a boolean: value");
    EXPECT_EQ(refused(R"({type:set_lore,lore:["x"],mode:append,entity:nonsense})"), "Unknown entity target 'nonsense'");
    // A list is no element of a list.
    EXPECT_EQ(refused("[[{type:discard}]]"), "Not an item modifier");
    EXPECT_EQ(refused("{type:sequence,functions:[[{type:discard}]]}"), "Not an item modifier");
    EXPECT_EQ(refused("{type:set_item,item:air}"), "Item must not be minecraft:air");
    EXPECT_EQ(refused("{type:set_count,count:{type:binomial,n:2147483647,p:0.5}}"),
              "A binomial number of more than 65536 rounds is not read by this server yet");
    EXPECT_EQ(refused("{type:set_count,count:{type:uniform,min:-2147483648,max:2147483647}}"), "Too wide a range for a number");
    EXPECT_EQ(refused("{type:filtered,item_filter:{predicates:{nonsense:{}}}}"), "Unknown predicate of a component 'nonsense'");
}

}  // namespace
