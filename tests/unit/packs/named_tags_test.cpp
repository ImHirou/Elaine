// SPDX-License-Identifier: GPL-3.0-or-later
// Tags of what a `/reload` reads anew (server/packs/named_tags.hpp): of loot tables, predicates, item modifiers, slot sources,
// numbers and recipes - what their files say, and that whoever reads a set of these takes the name of one.
//
// The forms are those of packs that people play: `dungeons-and-taverns` has its maps in a chest by such tags, and
// `blazeandcaves-advancements-pack` asks by one whether somebody has opened any chest there is.
#include "server/packs/named_tags.hpp"

#include <algorithm>
#include <string>
#include <vector>

#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "numbers.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_table.hpp"
#include "server/items/slot_source.hpp"
#include "server/packs/library.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/reading.hpp"
#include "server/records/advancement_set.hpp"

using namespace pack_numbers;
using server::LootRegistry;

namespace {

Strings names_of(const NamedTags::One* tag) {
    if (!tag) return {"(none)"};
    nbt::Doc doc;
    EXPECT_EQ(doc.parse(tag->entries, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    EXPECT_EQ(doc.size(), tag->entries.size());
    Strings out;
    for (const nbt::Tag t : doc.root().elements()) out.emplace_back(t.str());
    EXPECT_EQ(out.size(), tag->count);
    return out;
}

struct PackNamedTags : PackNumbers {
    Strings wrong;  // what was, "id: why"

    std::shared_ptr<const Library> read(const Strings& packs, const Library* last = nullptr) {
        const Resources files = laid(packs);
        const Numbers numbers;
        Problems problems(files);
        auto out = std::make_shared<Library>();
        out->version = last ? last->version + 1 : 1;
        const Reading r{files, numbers, problems, {}, last};
        read_loot(r, *out);
        read_advancements(r, *out);
        wrong.clear();
        for (const auto& w : problems.all()) wrong.push_back(w.id + ": " + w.what);
        EXPECT_FALSE(files.may().over());
        return out;
    }
    std::shared_ptr<const Library> of(const Strings& files) {
        put("a", files);
        return read({"a"});
    }
    static const NamedTags::One* tag(const Library& of, LootRegistry which, std::string_view name) {
        return of.loot->tags[static_cast<usize>(which)].find(name);
    }
};

Strings tables_of(const server::LootEntry& entry) {
    Strings out;
    for (const server::LootTable& t : entry.tables) out.push_back(t.name);
    return out;
}

// What somebody typed, read as a line of this library reads it.
template <class T, class Read>
bool typed(const Library& known, const std::string& snbt, T& out, std::string& why, Read&& read) {
    base::ByteBuf bytes;
    nbt::SnbtError wrong;
    EXPECT_TRUE(nbt::read_snbt_fully(snbt, bytes, wrong)) << snbt;
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    server::LootReading r{&known, why};
    return read(r, doc.root(), out);
}

const std::string kNothing = "={\"pools\":[]}";

}  // namespace

// As `dungeons-and-taverns` has it: maps that are there or not, whatever other packs of the same author are on.
TEST_F(PackNamedTags, AChestDrawsOfTheTablesOfATag) {
    const auto made = of({
        "x/loot_table/charts/village.json" + kNothing,
        "x/loot_table/charts/camp.json" + kNothing,
        "x/tags/loot_table/charts/common.json={\"values\":[{\"id\":\"x:charts/village\",\"required\":false},"
        "{\"id\":\"x:charts/none\",\"required\":false},{\"id\":\"x:charts/camp\",\"required\":false}]}",
        "x/tags/loot_table/charts/rare.json={\"values\":[{\"id\":\"x:charts/none\",\"required\":false}]}",
        "x/loot_table/chest.json={\"pools\":[{\"rolls\":1,\"entries\":["
        "{\"type\":\"minecraft:loot_table\",\"value\":\"#x:charts/common\",\"expand\":true,\"weight\":9},"
        "{\"type\":\"minecraft:loot_table\",\"value\":\"#x:charts/rare\",\"expand\":true}]}]}",
    });
    EXPECT_EQ(wrong, Strings{});
    EXPECT_EQ(names_of(tag(*made, LootRegistry::kTable, "x:charts/common")), (Strings{"x:charts/village", "x:charts/camp"}));
    EXPECT_EQ(names_of(tag(*made, LootRegistry::kTable, "x:charts/rare")), Strings{});
    const server::LootTable* const chest = server::named_loot_table(made.get(), "x:chest");
    ASSERT_TRUE(chest);
    const auto& entries = chest->pools.at(0).entries;
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(tables_of(entries[0]), (Strings{"x:charts/village", "x:charts/camp"}));
    EXPECT_TRUE(entries[0].expand);
    EXPECT_EQ(entries[0].weight, 9);
    EXPECT_EQ(tables_of(entries[1]), Strings{});  // (nobody is in it: that entry makes nothing)
}

// TagLoader, as for every registry: a file over another adds to it or says `replace`, a tag in a tag is opened, an entry is in it
// once; the jar's are entries as well.
TEST_F(PackNamedTags, TheirFilesLieOverOneAnother) {
    put("a", {"x/loot_table/a.json" + kNothing, "x/loot_table/b.json" + kNothing,
              "x/tags/loot_table/t.json={\"values\":[\"x:a\"]}", "x/tags/loot_table/anew.json={\"values\":[\"x:a\"]}"});
    put("b", {"x/tags/loot_table/t.json={\"values\":[\"#x:more\",\"x:a\",\"blocks/stone\"]}",
              "x/tags/loot_table/more.json={\"values\":[\"x:b\",\"x:a\"]}",
              "x/tags/loot_table/anew.json={\"values\":[\"x:b\"],\"replace\":true}"});
    const auto made = read({"a", "b"});
    EXPECT_EQ(wrong, Strings{});
    EXPECT_EQ(names_of(tag(*made, LootRegistry::kTable, "x:t")), (Strings{"x:a", "x:b", "minecraft:blocks/stone"}));
    EXPECT_EQ(names_of(tag(*made, LootRegistry::kTable, "x:anew")), Strings{"x:b"});
    // The next reading is another registry's, tags and all: nothing of what was is left.
    const auto later = read({"a"}, made.get());
    EXPECT_EQ(names_of(tag(*later, LootRegistry::kTable, "x:t")), Strings{"x:a"});
    EXPECT_EQ(names_of(tag(*later, LootRegistry::kTable, "x:more")), Strings{"(none)"});
    EXPECT_FALSE(tag(*read({}, later.get()), LootRegistry::kTable, "x:t"));
}

// What would keep vanilla from closing the registry fails a reload: an entry that a tag has to have and nobody has ("Unbound
// values in registry"), a tag that an entry names and nobody has ("Unbound tags"). A tag that names a tag that is not there is
// none, and nothing fails of that alone.
TEST_F(PackNamedTags, WhatTheyNameHasToBeThere) {
    auto made = of({"x/loot_table/a.json" + kNothing, "x/tags/loot_table/t.json={\"values\":[\"x:a\",\"x:gone\"]}"});
    EXPECT_EQ(wrong, Strings{": Unbound values in registry: x:gone (of the tag #x:t)"});
    EXPECT_EQ(names_of(tag(*made, LootRegistry::kTable, "x:t")), Strings{"x:a"});  // (at the start the server runs with that)

    of({"x/loot_table/t.json={\"pools\":[{\"rolls\":1,\"entries\":[{\"type\":\"loot_table\",\"value\":\"#x:none\"}]}]}"});
    EXPECT_EQ(wrong, Strings{"x:t: Unknown tag '#x:none' of minecraft:loot_table"});

    made = of({"x/loot_table/a.json" + kNothing, "x/tags/loot_table/t.json={\"values\":[\"x:a\",\"#x:none\"]}"});
    EXPECT_EQ(wrong, Strings{});
    EXPECT_EQ(names_of(tag(*made, LootRegistry::kTable, "x:t")), Strings{"(none)"});

    // A table that comes back to itself by a tag is as bad as one that does by its name.
    of({"x/tags/loot_table/t.json={\"values\":[\"x:a\"]}",
        "x/loot_table/a.json={\"pools\":[{\"rolls\":1,\"entries\":[{\"type\":\"loot_table\",\"value\":\"#x:t\"}]}]}"});
    EXPECT_EQ(wrong.size(), 1u);
}

// LIST_CODEC of each registry: SequenceFunction, CompositeLootItemCondition, CompositeSlotSource, and the numbers that are made
// of many - and where a modifier or a source may be a list, it may be a tag (INLINE_CODEC).
TEST_F(PackNamedTags, EverySetOfThemMayBeOne) {
    const std::string any = "={\"values\":[\"x:a\",\"x:b\"]}";
    const auto made = of({
        "x/item_modifier/a.json={\"type\":\"set_count\",\"count\":2}",
        "x/item_modifier/b.json={\"type\":\"furnace_smelt\"}",
        "x/item_modifier/all.json={\"type\":\"sequence\",\"functions\":\"#x:t\"}",
        "x/predicate/a.json={\"type\":\"survives_explosion\"}",
        "x/predicate/b.json={\"type\":\"killed_by_player\"}",
        "x/predicate/all.json={\"type\":\"any_of\",\"terms\":\"#x:t\"}",
        "x/slot_source/a.json={\"type\":\"empty\"}",
        "x/slot_source/b.json={\"type\":\"empty\"}",
        "x/slot_source/all.json={\"type\":\"group\",\"terms\":\"#x:t\"}",
        "x/context_int_provider/a.json=1",
        "x/context_int_provider/b.json=2",
        "x/context_int_provider/all.json={\"type\":\"add\",\"inputs\":\"#x:t\"}",
        "x/context_float_provider/a.json=0.5",
        "x/context_float_provider/b.json=2.5",
        "x/context_float_provider/all.json={\"type\":\"max\",\"inputs\":\"#x:t\"}",
        "x/loot_table/t.json={\"pools\":[],\"modifier\":\"#x:t\"}",
        "x/tags/item_modifier/t.json" + any,
        "x/tags/predicate/t.json" + any,
        "x/tags/slot_source/t.json" + any,
        "x/tags/context_int_provider/t.json" + any,
        "x/tags/context_float_provider/t.json" + any,
    });
    EXPECT_EQ(wrong, Strings{});
    const auto terms = [](const auto* of) {
        Strings out;
        if (of)
            for (const auto& t : of->terms) out.push_back(t.name);
        return out;
    };
    const Strings both{"x:a", "x:b"};
    EXPECT_EQ(terms(server::named_modifier(made.get(), "x:all")), both);
    EXPECT_EQ(terms(server::named_condition(made.get(), "x:all")), both);
    EXPECT_EQ(terms(server::named_slot_source(made.get(), "x:all")), both);
    EXPECT_EQ(terms(server::named_number(made.get(), "x:all", true)), both);
    EXPECT_EQ(terms(server::named_number(made.get(), "x:all", false)), both);
    const server::LootTable* const table = server::named_loot_table(made.get(), "x:t");
    ASSERT_TRUE(table && table->modifier.size() == 1);
    EXPECT_EQ(table->modifier[0].kind, server::ItemModifier::kSequence);
    EXPECT_EQ(terms(&table->modifier[0]), both);

    // ...and so in what somebody types: there it is the tags of what is in force, or none.
    const auto modifier = [](server::LootReading& r, nbt::Tag t, server::ItemModifier& m) { return read_item_modifier(r, t, m); };
    const auto source = [](server::LootReading& r, nbt::Tag t, server::SlotSource& s) { return read_slot_source(r, t, s); };
    std::string why;
    server::ItemModifier m;
    EXPECT_TRUE(typed(*made, "'#x:t'", m, why, modifier)) << why;
    EXPECT_EQ(terms(&m), both);
    server::SlotSource s;
    EXPECT_TRUE(typed(*made, "'#x:t'", s, why, source)) << why;
    EXPECT_EQ(terms(&s), both);
    server::ItemModifier in_a_list, of_none;
    EXPECT_FALSE(typed(*made, "['#x:t']", in_a_list, why, modifier));  // (TYPED_CODEC: an element is no set)
    EXPECT_FALSE(typed(Library{}, "'#x:t'", of_none, why, modifier));
    EXPECT_EQ(why, "Unknown tag '#x:t' of minecraft:item_modifier");
    // A file of the registry is one of them, and no set.
    of({"x/item_modifier/t.json=\"#x:t\"", "x/tags/item_modifier/t.json={\"values\":[]}"});
    EXPECT_EQ(wrong, Strings{"x:t: Not a JSON object"});
}

// A line of a few letters can name a tag of many thousand, and do so a thousand times.
TEST_F(PackNamedTags, WhatTheyMayTakeHasAnEnd) {
    Strings files{"x/loot_table/a.json" + kNothing};
    std::string all = "x/tags/loot_table/t.json={\"values\":[\"x:a\"";
    for (u32 i = 0; i < 400; ++i) {
        files.push_back("x/loot_table/n" + std::to_string(i) + ".json" + kNothing);
        all += ",\"x:n" + std::to_string(i) + "\"";
    }
    files.push_back(all + "]}");
    const auto made = of(files);
    EXPECT_EQ(wrong, Strings{});
    const auto read = [&](u32 times, std::string& why) {
        std::string line = "{pools:[{rolls:1,entries:[";
        for (u32 i = 0; i < times; ++i) line += std::string(i ? "," : "") + "{type:loot_table,value:'#x:t'}";
        server::LootTable out;
        return typed(*made, line + "]}]}", out, why,
                     [](server::LootReading& r, nbt::Tag t, server::LootTable& to) { return read_loot_table(r, t, to); });
    };
    std::string why;
    EXPECT_TRUE(read(100, why)) << why;
    EXPECT_FALSE(read(200, why));
    EXPECT_EQ(why, "The tags it names hold more than 65536 in all");
}

// LootTableTrigger, RecipeUnlockedTrigger, AdvancementRewards: as `blazeandcaves-advancements-pack` asks. An advancement whose
// file is what it was is another when the tag that it names holds something else.
TEST_F(PackNamedTags, AnAdvancementMayNameOne) {
    const std::string asks =
        "x/advancement/a.json={\"criteria\":{"
        "\"chest\":{\"trigger\":\"player_generates_container_loot\",\"conditions\":{\"loot_tables\":\"#x:chests\"}},"
        "\"recipe\":{\"trigger\":\"recipe_unlocked\",\"conditions\":{\"recipes\":\"#x:tools\"}}},"
        "\"rewards\":{\"loot\":\"#x:chests\"}}";
    const std::string makes = "{\"type\":\"crafting_shapeless\",\"ingredients\":[\"stick\"],\"result\":{\"id\":\"stone\"}}";
    const std::string tools = "x/tags/recipe/tools.json={\"values\":[\"x:stick\",\"x:axe\"]}";
    const Strings there{asks, "x/loot_table/igloo.json" + kNothing, "x/loot_table/temple.json" + kNothing,
                        "x/recipe/stick.json=" + makes, "x/recipe/axe.json=" + makes};
    const auto and_these = [&](std::initializer_list<std::string> more) {
        Strings all = there;
        all.insert(all.end(), more);
        put("a", all);
    };
    // (The jar's own name some as well.)
    const auto ours = [](Strings all) {
        std::erase_if(all, [](const std::string& name) { return !name.starts_with("x:"); });
        return all;
    };
    and_these({tools, "x/tags/loot_table/chests.json={\"values\":[\"x:igloo\",\"x:temple\"]}"});
    const auto first = read({"a"});
    ASSERT_EQ(wrong, Strings{});
    ASSERT_TRUE(first->advancements);
    EXPECT_EQ(ours(first->advancements->tables_named), (Strings{"x:igloo", "x:temple"}));
    EXPECT_EQ(ours(first->advancements->recipes_named), (Strings{"x:axe", "x:stick"}));
    EXPECT_EQ(read({"a"}, first.get())->advancements, first->advancements);  // (nothing is another: nobody is told)

    and_these({tools, "x/tags/loot_table/chests.json={\"values\":[\"x:igloo\"]}"});
    const auto then = read({"a"}, first.get());
    ASSERT_TRUE(then->advancements);
    EXPECT_NE(then->advancements, first->advancements);
    EXPECT_EQ(ours(then->advancements->tables_named), Strings{"x:igloo"});

    and_these({"x/tags/loot_table/chests.json={\"values\":[]}"});
    read({"a"}, then.get());
    EXPECT_EQ(wrong, Strings{"x:a: criteria.recipe: Unknown tag '#x:tools' of minecraft:recipe"});
}
