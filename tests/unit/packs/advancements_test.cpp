// SPDX-License-Identifier: GPL-3.0-or-later
// The advancements of data packs (server/packs/read/advancements.cpp, server/records/asks.cpp): first the oracle - of the jar's
// files alone the reader makes the program's own tables, row for row, and what each of the 4045 criteria asks is what the
// generator makes of it; then that a predicate folded into rows says what the evaluator says of the predicate it was; then packs
// written out by hand: every trigger with every field it has, the trees, what is wrong and how that is said, and what a player's
// file keeps of all of it. What a codec takes and what a trigger asks is read from the 26.3 jar.
//
// What no file of the jar's says, so that no oracle sees it, and the test that has a pack for it:
//   a trigger, or a field of one, that none of them names       EveryTriggerHasAllItsFields
//   `slots`, a count, a component: a stack beside its item      WhatOneIsFoundBy, ARowSaysOfAStackWhatThePredicateSays
//   a predicate that no row can say; one by its name            ARowSaysWhatThePredicateSays, TheSameFilesAreTheSameAdvancements
//   loot, a function, several recipes; one that there is not    WhatOneGives
//   more than 64 criteria, and lists of them                    AnAdvancementOfAHundredCriteria
//   a parent that there is not, or that comes back to itself    WhoStandsInNoTreeIsThereAllTheSame
//   a recipe that a filter has taken                            AFilterOverARecipeThatOneAsksFor
//   a title with parts of its own                               ATitleThatHasPartsKeepsThem
//   which advancements somebody has made                        WhatOneHasMadeGoesByNumber
#include <algorithm>
#include <bit>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "../loot_world.hpp"
#include "../nbt_bytes.hpp"
#include "item/codec.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/library.hpp"
#include "server/packs/read/readers.hpp"
#include "server/records/advancement_set.hpp"
#include "server/records/recipe_book.hpp"
#include "text/text.hpp"

#include PROTO_GEN_ADVANCEMENT_TABLES_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP

namespace {

using namespace server;
using namespace server::packs;
using pack_numbers::PackNumbers;
using Pack_ = pack_numbers::PackNumbers;
namespace gen = proto::gen::advancements;
namespace table = criteria::table;
namespace cond = criteria::cond;
namespace field = criteria::field;
using Set = server::packs::Advancements;
using Strings = std::vector<std::string>;

// This thread's advancements are a pack's for as long as this is there.
struct Now {
    explicit Now(const Set* set) {
        advancement::t_tables = set ? &set->tables : &advancement::kOwn;
        criteria::t_rows = advancement::t_tables->asks;
    }
    ~Now() { advancement::t_tables = &advancement::kOwn, criteria::t_rows = &criteria::kOwn; }
    Now(const Now&) = delete;
    Now& operator=(const Now&) = delete;
};

template <class T>
std::span<const T> span_of(const std::vector<T>& v) {
    return v;
}

// ---- a condition in words, by what it means and not by where its rows lie

const char* const kKinds[] = {"All",      "Any",       "Not",     "Item",    "Number",    "Recipe",    "Dimension",
                              "Type",     "State",     "Tag",     "Blocked", "Dealt",     "Baby",      "Variant",
                              "Height",   "Far",       "Fires",   "Table",   "Effects",   "Tool",      "Wears",
                              "Has",      "Enchanted", "Is",      "Direct",  "Vehicle",   "Passenger", "StandsOn",
                              "BlockAt",  "Biome",     "BiomeAt", "SmokeAt", "Structure", "LooksAt",   "DamageType",
                              "IsDirect", "Taken",     "Named",   "Cause",   "Done",      "Met",       "Beside"};
static_assert(std::size(kKinds) == std::size(cond::kCost) && cond::kBeside == std::size(kKinds) - 1);

std::string set_said(u32 set) {
    std::string out = "{";
    const table::Set& s = criteria::rows().sets[set];
    for (u32 i = 0; i < s.n; ++i) {
        const table::Span& span = criteria::rows().spans[s.first + i];
        out += (i ? " " : "") + std::to_string(span.lo) + (span.lo == span.hi ? "" : "-" + std::to_string(span.hi));
    }
    return out + "}";
}
std::string range_said(u32 range) {
    const table::Range& r = criteria::rows().ranges[range];
    std::ostringstream out;
    out.precision(17);
    out << "[" << r.min << "," << r.max << "]";
    return out.str();
}
std::string said(u32 which) {
    const table::Cond& c = criteria::cond_at(which);
    std::string out = kKinds[c.kind];
    const auto n = [&] { out += " " + std::to_string(c.n); };
    switch (c.kind) {
        case cond::kAll:
        case cond::kAny: {
            Strings all;
            for (u32 i = 0; i < c.n; ++i) all.push_back(said(criteria::rows().refs[c.a + i]));
            std::sort(all.begin(), all.end());
            out += "(";
            for (const std::string& s : all) out += (out.back() == '(' ? "" : ", ") + s;
            return out + ")";
        }
        case cond::kNot:
        case cond::kDirect:
        case cond::kCause:
        case cond::kVehicle:
        case cond::kPassenger:
        case cond::kTool: return out + "(" + said(c.a) + ")";
        case cond::kWears: return n(), out + "(" + said(c.a) + ")";
        case cond::kNumber:
        case cond::kHeight:
        case cond::kFires:
        case cond::kDealt:
        case cond::kTaken: return out + range_said(c.a);
        case cond::kFar: return n(), out + range_said(c.a);
        case cond::kItem:
        case cond::kType:
        case cond::kState:
        case cond::kStandsOn:
        case cond::kBiome:
        case cond::kBiomeAt:
        case cond::kStructure:
        case cond::kLooksAt: return out + set_said(c.a);
        case cond::kEffects:
        case cond::kDamageType: return n(), out + set_said(c.a);
        case cond::kDamageTag: {  // (a pack's says which types those are)
            out = "DamageType " + std::to_string(c.n) + "{";
            u32 lo = 0, last = 0;
            bool open = false;
            const auto close = [&] {
                if (open)
                    out += (out.back() == '{' ? "" : " ") + std::to_string(lo) + (lo == last ? "" : "-" + std::to_string(last));
                open = false;
            };
            for (u32 t = 0; t < std::size(proto::gen::damage::kTypes); ++t) {
                if (!entity::damage_of(t).is(1ull << c.a)) {
                    close();
                    continue;
                }
                if (!open) open = true, lo = t;
                last = t;
            }
            close();
            return out + "}";
        }
        case cond::kBlockAt: return out + " " + std::to_string(c.b) + set_said(c.a);
        case cond::kDimension:
        case cond::kBlocked:
        case cond::kBaby:
        case cond::kSmokeAt:
        case cond::kIsDirect: return n(), out;
        case cond::kVariant: return out + " " + std::to_string(c.a) + "/" + std::to_string(c.b);
        case cond::kHas: return out + " " + std::to_string(c.a);
        case cond::kEnchanted: return out + " " + std::to_string(c.a) + range_said(c.b);
        case cond::kIs: {
            const criteria::Beside* const own = criteria::rows().beside;
            const std::span<const u8> value = own ? std::span<const u8>(own->values[c.a].second) : criteria::exact_value(c.a);
            out += " " + std::to_string(own ? own->values[c.a].first : u32{table::kComponents[c.a].type}) + ":";
            for (const u8 b : value) out += " " + std::to_string(b);
            return out;
        }
        case cond::kRecipe: return "Named " + std::string(recipe_id(static_cast<RecipeNumber>(c.a)));
        case cond::kTable:
        case cond::kNamed: return "Named " + std::string(criteria::rows().names[c.a]);
        case cond::kDone: return n(), out + " " + std::string(advancement::id(c.a));
        case cond::kMet:
            return n(), out + " " + std::string(advancement::id(advancement::of(c.a))) + " " +
                            std::string(advancement::criterion_name(c.a));
        default: return out;
    }
}
// A criterion: what it asks of what, sorted.
std::string all_said(u32 criterion) {
    Strings all;
    for (const table::Term& t : criteria::terms_of(criterion)) all.push_back(std::to_string(t.field) + ":" + said(t.cond));
    std::sort(all.begin(), all.end());
    std::string out;
    for (const std::string& s : all) out += (out.empty() ? "" : " & ") + s;
    return out;
}
std::vector<u16> listed(std::span<const u16> of) {
    std::vector<u16> out(of.begin(), of.end());
    std::sort(out.begin(), out.end());
    return out;
}

std::shared_ptr<const Set> of_the_jar() {
    static const std::shared_ptr<const Set> kMade = [] {
        oracle::Jar jar;
        Library made;
        read_advancements(jar.reading(), made);
        return made.advancements;
    }();
    return kMade;
}

}  // namespace

// ---------------------------------------------------------------------------- the oracle

TEST(PackAdvancements, OfTheJarsFilesItMakesTheProgramsRows) {
    const std::shared_ptr<const Set> made = of_the_jar();
    ASSERT_TRUE(made);
    ASSERT_EQ(made->tables.count, gen::kCount);
    EXPECT_EQ(made->tables.shown, gen::kShown);
    EXPECT_EQ(made->tables.criteria, gen::kCriteria);
    EXPECT_EQ(made->tables.trees, gen::kRoots);

    // (What it gives is a recipe by its number in the program, and by its name in a pack's.)
    std::vector<gen::Row> rows = made->rows;
    for (usize a = 0; a < gen::kCount; ++a) {
        if (rows[a].gives == gen::kNone) continue;
        const Set::Gift& gift = made->gifts[rows[a].gives];
        ASSERT_TRUE(gift.recipes.size() == 1 && gift.loot.empty() && gift.function.empty())
            << advancement::id(static_cast<u32>(a));
        ASSERT_NE(gen::kRows[a].gives, gen::kNone);
        EXPECT_EQ(gift.recipes[0], recipe_id(gen::kRows[a].gives));
        rows[a].gives = gen::kRows[a].gives;
    }
    EXPECT_TRUE(oracle::same_rows(span_of(rows), gen::kRows));
    // (What an icon has of components stands there in the order of the file, and here in that of their numbers: of the two with
    // the raiders' banner, which has four.)
    ASSERT_EQ(made->bytes.size(), std::size(gen::kBytes));
    u32 otherwise = 0;
    for (u32 a = 0; a < gen::kCount; ++a) {
        const auto of = [&](const u8* all) { return std::vector<u8>(all + rows[a].bytes, all + rows[a + 1].bytes); };
        std::vector<u8> mine = of(made->bytes.data()), own = of(gen::kBytes);
        if (mine == own) continue;
        ++otherwise;
        std::sort(mine.begin(), mine.end()), std::sort(own.begin(), own.end());
        EXPECT_EQ(mine, own) << advancement::id(a);
    }
    EXPECT_EQ(otherwise, 2u);
    EXPECT_TRUE(oracle::same_rows(span_of(made->requirements), gen::kRequirements));
    EXPECT_TRUE(oracle::same_rows(span_of(made->tree), gen::kTree));
    EXPECT_TRUE(oracle::same_rows(span_of(made->roots), gen::kTrees));
    EXPECT_TRUE(oracle::same_rows(span_of(made->by_id), gen::kById));
    EXPECT_TRUE(oracle::same_rows(span_of(made->advancement_of), gen::kAdvancementOf));
    EXPECT_TRUE(oracle::same_rows(span_of(made->trigger_of), gen::kTriggerOf));
    EXPECT_TRUE(oracle::same_rows(span_of(made->names), gen::kNames));
    EXPECT_TRUE(oracle::same_rows(span_of(made->name_of), gen::kNameOf));
    for (u32 c = 0; c < gen::kCriteria; ++c) ASSERT_TRUE(made->jar_of[c] == c && made->of_jar[c] == c) << c;

    // The titles and descriptions, which are no bytes of these: what an announcement says of each.
    ASSERT_EQ(made->displays.size(), gen::kShown);
    const auto named = [](u32 a) {
        base::ByteBuf out;
        advancement::name(a).encode(out);
        return std::vector<u8>(out.data, out.data + out.len);
    };
    std::vector<std::vector<u8>> own;
    for (u32 a = 0; a < gen::kCount; ++a) own.push_back(named(a));
    const Now now(made.get());
    for (u32 a = 0; a < gen::kCount; ++a) EXPECT_EQ(named(a), own[a]) << advancement::id(a);
}

// What each asks, by what it means: the generator's rows and the reader's lie in another order, and a tag of damage types is its
// bit there and its types here. Nothing of the jar's is beside the rows.
TEST(PackAdvancements, OfTheJarsCriteriaItAsksWhatTheProgramAsks) {
    const std::shared_ptr<const Set> made = of_the_jar();
    ASSERT_TRUE(made);
    const criteria::Beside& beside = made->asks.beside;
    EXPECT_TRUE(beside.conditions.empty() && beside.items.empty() && beside.effects.empty() && beside.potions.empty() &&
                beside.places.empty());
    Strings own(gen::kCriteria);
    for (u32 c = 0; c < gen::kCriteria; ++c) own[c] = all_said(c);
    const Now now(made.get());
    u32 differ = 0;
    for (u32 c = 0; c < gen::kCriteria; ++c) {
        const std::string mine = all_said(c);
        if (mine != own[c] && ++differ <= 20)
            ADD_FAILURE() << advancement::id(advancement::of(c)) << ", " << advancement::criterion_name(c) << ": " << mine
                          << ", and in the program " << own[c];
        const table::Criterion &a = made->asks.criteria[c], &b = table::kCriteria[c];
        ASSERT_TRUE(a.first == b.first && a.terms == b.terms && a.trigger == b.trigger && a.order == b.order && !a.asks)
            << advancement::id(advancement::of(c)) << ", " << advancement::criterion_name(c) << " " << a.order << " " << b.order;
    }
    EXPECT_EQ(differ, 0u);
}

// ...and is found by the same ways.
TEST(PackAdvancements, OfTheJarsCriteriaEachIsFoundAsInTheProgram) {
    const std::shared_ptr<const Set> made = of_the_jar();
    ASSERT_TRUE(made);
    const auto ways = [] {
        std::map<std::string, std::vector<u16>> out;
        for (u32 t = 0; t < trigger::kCount; ++t) out["trigger " + std::to_string(t)] = listed(criteria::of_trigger(t));
        for (u32 i = 0; i + 1 < std::size(table::kItemFirst); ++i)
            out["item " + std::to_string(i)] = listed(criteria::of_item(i));
        for (u32 b = 0; b + 1 < std::size(table::kBiomeFirst); ++b)
            out["biome " + std::to_string(b)] = listed(criteria::of_biome(b));
        for (u32 r = 0; r < std::size(table::kOfRecipe); ++r)
            out["recipe " + std::to_string(r)] = listed(criteria::of_recipe(r, recipe_id(static_cast<RecipeNumber>(r))));
        return out;
    };
    const auto own = ways();
    const std::string entered = set_said(criteria::rows().entered);
    const Now now(made.get());
    const auto mine = ways();
    for (const auto& [way, all] : own) EXPECT_EQ(mine.at(way), all) << way;
    EXPECT_EQ(set_said(criteria::rows().entered), entered);
    EXPECT_TRUE(criteria::rows().of_any_item.empty());
}

namespace {

// Its bytes in update_advancements, behind its own name: of which the first is how long that is.
std::span<const u8> said_of(u32 a) { return advancement::wire(a).subspan(1 + advancement::id(a).size()); }
// All there is to an advancement but where it is drawn, in words and by names.
Strings all_there_is(u32 a) {
    const advancement::Tables& t = advancement::tables();
    const gen::Row& row = t.rows[a];
    const advancement::Range criteria = advancement::criteria(a);
    const u32 parent = advancement::parent(a);
    Strings out{"below " + std::string(parent == advancement::kNone ? "none" : advancement::id(parent)),
                "flags " + std::to_string(row.flags), "points " + std::to_string(advancement::reward(a).experience),
                std::to_string(said_of(a).size()) + " bytes"};
    if (row.gives != gen::kNone)
        out.push_back("gives " + (t.packs ? t.packs->gifts[row.gives].recipes.at(0) : std::string(recipe_id(row.gives))));
    for (u32 i = 0; i < row.requirements; ++i) out.push_back("one of " + std::to_string(t.requirements[row.requirement + i]));
    for (u32 c = criteria.first; c < criteria.first + criteria.count; ++c)
        out.push_back(std::string(advancement::criterion_name(c)) + ", trigger " + std::to_string(advancement::trigger_of(c)) +
                      ": " + all_said(c));
    return out;
}

}  // namespace

// The jar's files once more as a pack's, under a name of the pack's: x:story/mine_stone beside minecraft:story/mine_stone. Each
// says of itself what its twin says, stands below the jar's - for that is what its file names -, and is asked for when it is.
TEST(PackAdvancements, OfTheSameFilesInAPackItMakesTheSameRows) {
    oracle::Twice twice({"advancement"});
    Library made;
    read_advancements(twice.reading(), made);
    ASSERT_TRUE(made.advancements);
    Strings ids;
    std::vector<Strings> own;
    for (u32 a = 0; a < gen::kCount; ++a) ids.emplace_back(advancement::id(a)), own.push_back(all_there_is(a));
    std::vector<std::vector<u8>> bytes;
    for (u32 a = 0; a < gen::kCount; ++a) {
        const auto of = said_of(a);
        bytes.emplace_back(of.begin(), of.end());
    }

    const Now now(made.advancements.get());
    ASSERT_EQ(advancement::tables().count, 2 * gen::kCount);
    ASSERT_EQ(advancement::tables().criteria, 2 * gen::kCriteria);
    std::vector<u16> twin(advancement::tables().criteria);  // of each criterion the one it is the same as
    u32 differ = 0, moved = 0;
    for (u32 a = 0; a < gen::kCount; ++a) {
        const u32 jars = advancement::find(ids[a]), packs = advancement::find("x" + ids[a].substr(ids[a].find(':')));
        ASSERT_TRUE(jars != advancement::kNone && packs != advancement::kNone) << ids[a];
        for (const u32 one : {jars, packs}) {
            const Strings mine = all_there_is(one);
            if (mine != own[a] && ++differ <= 20)
                ADD_FAILURE() << advancement::id(one) << ": " << testing::PrintToString(mine) << ", and in the program "
                              << testing::PrintToString(own[a]);
        }
        const advancement::Range from = advancement::criteria(jars), to = advancement::criteria(packs);
        ASSERT_EQ(from.count, to.count);
        for (u32 i = 0; i < to.count; ++i) {
            twin[from.first + i] = static_cast<u16>(from.first + i), twin[to.first + i] = static_cast<u16>(from.first + i);
            EXPECT_NE(made.advancements->jar_of[from.first + i], advancement::kNone);
            EXPECT_EQ(made.advancements->jar_of[to.first + i], advancement::kNone);  // (a player's file has it by its names)
        }
        // (The bytes: a twin's are the jar's but for the eight that say where it is drawn, and for the order of what the two
        // icons with the raiders' banner have.)
        const auto of = said_of(packs);
        ASSERT_EQ(of.size(), bytes[a].size()) << ids[a];
        usize first = 0, last = of.size();
        while (first < last && of[first] == bytes[a][first]) ++first;
        while (last > first && of[last - 1] == bytes[a][last - 1]) --last;
        moved += last - first > 8;
    }
    EXPECT_EQ(differ, 0u);
    EXPECT_LE(moved, 2u);

    // By every way that leads to one of the jar's its twin is found as well, and by no other.
    const auto both = [&](std::span<const u16> of, const std::string& way) {
        std::vector<u16> jars, packs;
        for (const u16 c : of) (twin[c] == c ? jars : packs).push_back(twin[c]);
        std::sort(jars.begin(), jars.end()), std::sort(packs.begin(), packs.end());
        EXPECT_EQ(jars, packs) << way;
        return jars.size();
    };
    usize found = 0;
    for (u32 t = 0; t < trigger::kCount; ++t) both(criteria::of_trigger(t), "trigger " + std::to_string(t));
    for (u32 i = 0; i + 1 < std::size(table::kItemFirst); ++i) {
        const usize n = both(criteria::of_item(i), "item " + std::to_string(i));
        EXPECT_EQ(n, table::kItemFirst[i + 1] - table::kItemFirst[i]) << i;
        found += n;
    }
    for (u32 b = 0; b + 1 < std::size(table::kBiomeFirst); ++b)
        found += both(criteria::of_biome(b), "biome " + std::to_string(b));
    for (u32 r = 0; r < std::size(table::kOfRecipe); ++r)
        found += both(criteria::of_recipe(r, recipe_id(static_cast<RecipeNumber>(r))), "recipe " + std::to_string(r));
    EXPECT_GT(found, 3000u);
}

// ---------------------------------------------------------------------------- rows and the evaluator

namespace {

// LootWorld as conditions.hpp asks a world.
struct RowWorld {
    LootWorld& level;
    LootContext& ctx;
    double here[3];
    mutable LootWork purse{1 << 20};
    item::ItemStack held{};
    LootWork* work() const { return &purse; }
    u32 type(u32 row) const { return level.type(row); }
    bool living(u32 row) const { return level.flags(row).living; }
    bool young(u32 row) const { return level.flags(row).baby; }
    u32 variant(u32) const { return 0; }
    void at(u32 row, double (&out)[3]) const { level.place(row, out); }
    void player_at(double (&out)[3]) const { std::copy_n(here, 3, out); }
    u32 dimension() const { return 0; }
    const item::ItemStack& worn(u32 row, u32 slot) const {
        static const item::ItemStack kNone_;
        const auto& worn = level.all.at(row).worn;
        const auto it = worn.find(slot);
        return it == worn.end() ? kNone_ : it->second;
    }
    bool in_biome(u32, u32 set) const { return criteria::in(set, level.biome_here); }
    bool in_structure(u32, u32) const { return false; }
    bool has_made(u32, u32, bool) const { return false; }
    bool has_met(u32, u32, bool) const { return false; }
    bool stands_on(u32, u32) const { return false; }
    bool looks_at(u32, u32) const { return false; }
    u32 vehicle(u32 row) const { return level.vehicle(row); }
    template <class F>
    bool any_passenger(u32 row, F&& f) const {
        const auto& all = level.all.at(row).passengers;
        return std::any_of(all.begin(), all.end(), f);
    }
    i32 fires(u32) const { return -1; }
    u32 row_of(u32 slot) const { return slot; }
    u32 block(const proto::BlockPos& pos) const { return level.state(pos); }
    bool biome_at(const proto::BlockPos&, u32 set) const { return criteria::in(set, level.biome_here); }
    bool smoke_is(const proto::BlockPos&, bool wanted) const { return !wanted; }
    bool beside(u32 i, u32 row) const {
        ctx.of(LootTarget::kThis) = row;
        ctx.has_origin = true;
        std::copy_n(here, 3, ctx.origin);
        return holds(criteria::rows().beside->conditions[i], ctx);
    }
    bool beside_gone(u32, u32) const { return false; }
    bool beside_at(u32 i, const proto::BlockPos& pos, const item::ItemStack& tool) const {
        ctx.of(LootTarget::kThis) = 0;
        ctx.has_origin = true, ctx.origin[0] = pos.x + 0.5, ctx.origin[1] = pos.y + 0.5, ctx.origin[2] = pos.z + 0.5;
        ctx.has_state = true, ctx.state = level.state(pos), ctx.block = pos, ctx.tool = &tool;
        return holds(criteria::rows().beside->conditions[i], ctx);
    }
};

}  // namespace

// A predicate asked by the evaluator as it was read, and asked by its rows: of every world the two say the same. Each is made of
// parts that fit a row and parts that do not.
TEST(PackAdvancements, ARowSaysWhatThePredicateSays) {
    const char* const kParts[] = {
        "'minecraft:entity_type':'minecraft:cow'",
        "'minecraft:entity_type':['minecraft:cow','minecraft:player','minecraft:zombie']",
        "'minecraft:entity_type':'#minecraft:skeletons'",
        "'minecraft:flags':{'is_baby':true}",
        "'minecraft:flags':{'is_baby':false,'is_on_fire':true}",
        "'minecraft:flags':{'is_sneaking':true}",
        "'minecraft:location':{'position':{'y':{'min':60,'max':70}}}",
        "'minecraft:location':{'position':{'x':{'max':3},'y':{'min':64}}}",
        "'minecraft:location':{'dimension':'minecraft:overworld'}",
        "'minecraft:location':{'dimension':'minecraft:the_nether'}",
        "'minecraft:location':{'dimension':'x:nowhere'}",
        "'minecraft:location':{'biomes':'minecraft:plains','light':{'light':{'min':5}}}",
        "'minecraft:location':{'biomes':'#minecraft:is_forest'}",
        "'minecraft:distance':{'absolute':{'max':5}}",
        "'minecraft:distance':{'horizontal':{'min':3},'y':{'max':2}}",
        "'minecraft:distance':{'x':{'max':2},'z':{'min':1}}",
        "'minecraft:equipment':{'mainhand':{'items':'minecraft:stick'}}",
        "'minecraft:equipment':{'mainhand':{'items':'minecraft:stick','count':{'min':2}},'head':{'items':'minecraft:air'}}",
        "'minecraft:equipment':{'mainhand':{'count':3}}",
        "'minecraft:vehicle':{'minecraft:entity_type':'minecraft:cow'}",
        "'minecraft:passenger':{'minecraft:flags':{'is_baby':false}}",
        "'minecraft:entity_tags':{'any_of':['a','b']}",
        "'minecraft:team':'red'",
        "'minecraft:effects':{'minecraft:speed':{'amplifier':1}}",
        "'minecraft:type_specific/player':{'gamemode':['survival'],'level':{'min':3}}",
    };
    std::mt19937 random(26);
    const auto draw = [&](u32 n) { return static_cast<u32>(random() % n); };
    namespace type = proto::gen::entity_type;
    u32 yes = 0, no = 0;
    for (u32 round = 0; round < 400; ++round) {
        // ---- a condition: one to three parts, and what composes them
        const auto predicate = [&] {
            std::string out;
            std::set<std::string> keys;
            for (u32 i = 0, n = 1 + draw(3); i < n; ++i) {
                const std::string part = kParts[draw(std::size(kParts))];
                if (!keys.insert(part.substr(0, part.find(':', 12))).second) continue;
                out += (out.empty() ? "" : ",") + part;
            }
            return "{type:'minecraft:entity_properties',entity:'this',predicate:{" + out + "}}";
        };
        std::string text = predicate();
        switch (draw(5)) {
            case 0: text = "{type:'minecraft:inverted',term:" + text + "}"; break;
            case 1: text = "{type:'minecraft:any_of',terms:[" + text + "," + predicate() + "," + predicate() + "]}"; break;
            case 2:
                text = "{type:'minecraft:all_of',terms:[" + text + ",{type:'minecraft:inverted',term:" + predicate() + "}]}";
                break;
            default: break;
        }
        const std::vector<u8> tag = tag_of("{trigger:'minecraft:tick',conditions:{player:" + text + "}}");
        ASSERT_FALSE(tag.empty()) << text;
        nbt::Doc doc;
        ASSERT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        std::string why;
        Allowance may;
        criteria::Maker maker(nullptr, may, nullptr, nullptr);
        criteria::Lacks lacks;
        std::vector<criteria::Asked> asked(1);
        ASSERT_TRUE(maker.read(doc.root(), asked[0], lacks, why)) << text << ": " << why;
        LootCondition as_read;
        ASSERT_TRUE(read_loot_condition(doc.root().get("conditions").get("player"), as_read, why)) << why;
        const u32 hashes[] = {1};
        const u16 ranks[] = {0};
        criteria::Made made;
        ASSERT_TRUE(maker.finish(std::move(asked), hashes, ranks, made, why)) << why;
        ASSERT_EQ(made.criteria[0].terms, 1u);

        for (u32 w = 0; w < 40; ++w) {
            LootWorld level;
            const u32 types[] = {type::kCow, type::kPlayer, type::kZombie, type::kSkeleton, type::kItem};
            for (u32 who = 0; who < 3; ++who) {
                LootWorld::One& one = level.all[who];
                one.type = types[draw(5)];
                one.is_player = one.type == type::kPlayer;
                one.at[0] = draw(8), one.at[1] = 58 + draw(14), one.at[2] = draw(8);
                one.flags.living = one.type != type::kItem;
                one.flags.baby = one.flags.living && draw(2);
                one.flags.on_fire = draw(2), one.flags.sneaking = draw(2);
                if (draw(2)) one.worn[item::equip::kMainhand] = item::ItemStack(proto::gen::item::kStick, 1 + draw(4));
                if (draw(3) == 0) one.effects.push_back({0, static_cast<i32>(draw(3)), 100, false, true});
                if (draw(2)) one.tags.push_back("a");
                if (draw(2)) one.team = "red";
                one.player.level = static_cast<i32>(draw(6)), one.player.mode = draw(3);
            }
            if (draw(2)) level.all[0].vehicle = 1, level.all[1].passengers = {0};
            if (draw(2)) level.all[0].passengers = {2}, level.all[2].vehicle = 0;
            const u32 biomes[] = {world::find_biome("minecraft:plains"), world::find_biome("minecraft:forest"),
                                  world::find_biome("minecraft:desert")};
            level.biome_here = biomes[draw(3)], level.light_here = static_cast<i32>(draw(10));
            Script script;
            LootContext a{level, script.draws()}, b{level, script.draws()};
            RowWorld world{level, b, {4, 64, 4}};
            a.has_origin = true, a.origin[0] = 4, a.origin[1] = 64, a.origin[2] = 4;
            a.of(LootTarget::kThis) = 0;
            const bool as_it_is = holds(as_read, a);
            const criteria::Rows* const before = std::exchange(criteria::t_rows, &made.rows);
            const bool as_rows = criteria::of_entity(world, made.terms[0].cond, 0);
            const std::string rows = said(made.terms[0].cond);
            criteria::t_rows = before;
            ASSERT_EQ(as_rows, as_it_is) << text << "\n"
                                         << rows << "\nof a " << level.all[0].type << " at " << level.all[0].at[0];
            ++(as_it_is ? yes : no);
        }
    }
    EXPECT_GT(yes, 2000u);
    EXPECT_GT(no, 2000u);
}

// ...and of a stack.
TEST(PackAdvancements, ARowSaysOfAStackWhatThePredicateSays) {
    const char* const kItems[] = {
        "{}",
        "{items:'minecraft:stick'}",
        "{items:['minecraft:stick','minecraft:stone']}",
        "{items:'#minecraft:planks',count:{min:3}}",
        "{count:2}",
        "{items:'minecraft:diamond_sword',predicates:{'minecraft:enchantments':[{enchantments:'minecraft:sharpness',levels:{min:"
        "3}}]}}",
        "{predicates:{'minecraft:enchantments':[{enchantments:'minecraft:sharpness'}]}}",
        "{predicates:{'minecraft:enchantments':[{levels:{min:2}}]}}",
        "{predicates:{'minecraft:jukebox_playable':{}}}",
        "{components:{'minecraft:damage':5}}",
        "{components:{'minecraft:damage':5},predicates:{'minecraft:damage':{durability:{min:1}}}}",
        "{items:[]}",
        "{items:'minecraft:air'}",
    };
    const char* const kStacks[] = {
        "{id:'minecraft:stick',count:1}",
        "{id:'minecraft:stone',count:2}",
        "{id:'minecraft:oak_planks',count:3}",
        "{id:'minecraft:birch_planks',count:2}",
        "{id:'minecraft:diamond_sword',count:1}",
        "{id:'minecraft:diamond_sword',count:1,components:{'minecraft:damage':5}}",
        "{id:'minecraft:diamond_sword',count:1,components:{'minecraft:enchantments':{'minecraft:sharpness':2}}}",
        "{id:'minecraft:diamond_sword',count:1,components:{'minecraft:enchantments':{'minecraft:sharpness':4}}}",
        "{id:'minecraft:music_disc_13',count:1}",
    };
    std::vector<item::ItemStack> stacks(1);
    for (const char* text : kStacks) {
        nbt::Doc doc;
        const std::vector<u8> tag = tag_of(text);
        ASSERT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        ASSERT_EQ(item::stack_from_nbt(doc.root(), stacks.emplace_back()), item::Verdict::kOk) << text;
    }
    u32 yes = 0;
    for (const char* text : kItems) {
        const std::vector<u8> tag = tag_of(std::string("{trigger:'consume_item',conditions:{item:") + text + "}}");
        nbt::Doc doc;
        ASSERT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone) << text;
        std::string why;
        LootReading r{nullptr, why};
        ItemFilter as_read;
        ASSERT_TRUE(read_item_filter(r, doc.root().get("conditions").get("item"), as_read)) << why;
        Allowance may;
        criteria::Maker maker(nullptr, may, nullptr, nullptr);
        criteria::Lacks lacks;
        std::vector<criteria::Asked> asked(1);
        ASSERT_TRUE(maker.read(doc.root(), asked[0], lacks, why)) << why;
        const u32 hashes[] = {1};
        const u16 ranks[] = {0};
        criteria::Made made;
        ASSERT_TRUE(maker.finish(std::move(asked), hashes, ranks, made, why)) << why;
        for (const item::ItemStack& stack : stacks) {
            const criteria::Rows* const before = std::exchange(criteria::t_rows, &made.rows);
            const bool as_rows = criteria::of_stack(made.terms[0].cond, stack);
            criteria::t_rows = before;
            EXPECT_EQ(as_rows, as_read.test(stack)) << text << " of item " << stack.item() << " x" << stack.count();
            yes += as_rows;
        }
    }
    EXPECT_GT(yes, 15u);
}

// ...and of a block's place, of what stands there and beside it, and with what it was done.
TEST(PackAdvancements, ARowSaysOfAPlaceWhatThePredicateSays) {
    const char* const kParts[] = {
        "{type:'match_block',blocks:'stone'}",
        "{type:'match_block',blocks:['stone','oak_stairs']}",
        "{type:'match_block',blocks:'oak_stairs',state:{half:'bottom'}}",
        "{type:'match_block',state:{waterlogged:'true'}}",
        "{type:'match_block',blocks:'#minecraft:stairs'}",
        "{type:'location_check',offsetX:1,predicate:{block:{blocks:'stone'}}}",
        "{type:'location_check',offsetX:-1,predicate:{block:{blocks:'oak_stairs',state:{half:'top'}},biomes:'minecraft:plains'}}",
        "{type:'location_check',predicate:{biomes:['minecraft:plains','minecraft:desert']}}",
        "{type:'location_check',predicate:{smokey:true}}",
        "{type:'location_check',predicate:{light:{light:{min:5}},biomes:'minecraft:desert'}}",
        "{type:'location_check',offsetX:9,predicate:{block:{blocks:'stone'}}}",
        "{type:'location_check',predicate:{block:{blocks:'air'}}}",
        "{type:'location_check',predicate:{position:{x:{min:4}}}}",
        "{type:'match_tool',predicate:{items:'minecraft:stick'}}",
        "{type:'match_tool',predicate:{items:'minecraft:stick',count:2}}",
        "{type:'match_tool'}",
        "{type:'entity_properties',entity:'this',predicate:{'minecraft:entity_type':'minecraft:player'}}",
    };
    const auto state_of = [](std::string_view block, u32 nth) {
        return static_cast<world::BlockState>(world::block_info(world::find_block(block)).first_state + nth);
    };
    std::mt19937 random(777);
    const auto draw = [&](u32 n) { return static_cast<u32>(random() % n); };
    u32 yes = 0, no = 0;
    for (u32 round = 0; round < 300; ++round) {
        std::string text = kParts[draw(std::size(kParts))];
        const std::string other = kParts[draw(std::size(kParts))];
        switch (draw(5)) {
            case 0: text = "{type:'inverted',term:" + text + "}"; break;
            case 1: text = "{type:'any_of',terms:[" + text + "," + other + "]}"; break;
            case 2: text = "{type:'all_of',terms:[" + text + ",{type:'inverted',term:" + other + "}]}"; break;
            default: break;
        }
        const std::vector<u8> tag = tag_of("{trigger:'item_used_on_block',conditions:{location:" + text + "}}");
        nbt::Doc doc;
        ASSERT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone) << text;
        std::string why;
        Allowance may;
        criteria::Maker maker(nullptr, may, nullptr, nullptr);
        criteria::Lacks lacks;
        std::vector<criteria::Asked> asked(1);
        ASSERT_TRUE(maker.read(doc.root(), asked[0], lacks, why)) << text << ": " << why;
        LootCondition as_read;
        ASSERT_TRUE(read_loot_condition(doc.root().get("conditions").get("location"), as_read, why)) << why;
        const u32 hashes[] = {1};
        const u16 ranks[] = {0};
        criteria::Made made;
        ASSERT_TRUE(maker.finish(std::move(asked), hashes, ranks, made, why)) << why;
        ASSERT_EQ(made.criteria[0].terms, 1u);
        for (u32 w = 0; w < 40; ++w) {
            LootWorld level;
            level.all[0].type = proto::gen::entity_type::kPlayer, level.all[0].is_player = true;
            for (const i64 x : {3, 4, 5, 13})
                if (const u32 which = draw(3))
                    level.blocks[x] =
                        which == 1 ? state_of("minecraft:stone", 0)
                                   : state_of("minecraft:oak_stairs",
                                              draw(world::block_info(world::find_block("minecraft:oak_stairs")).state_count));
            const char* const biomes[] = {"minecraft:plains", "minecraft:forest", "minecraft:desert"};
            level.biome_here = world::find_biome(biomes[draw(3)]), level.light_here = static_cast<i32>(draw(10));
            const item::ItemStack tool = draw(3) ? item::ItemStack(proto::gen::item::kStick, 1 + draw(3)) : item::ItemStack();
            const proto::BlockPos pos{4, 64, 4};
            Script script;
            LootContext a{level, script.draws()}, b{level, script.draws()};
            const RowWorld world{level, b, {4, 65, 4}};
            // "ORIGIN, Vec3.atCenterOf(pos); THIS_ENTITY, player; BLOCK_STATE, level.getBlockState(pos); TOOL"
            a.of(LootTarget::kThis) = 0, a.has_origin = true, a.origin[0] = 4.5, a.origin[1] = 64.5, a.origin[2] = 4.5;
            a.has_state = true, a.state = level.state(pos), a.block = pos, a.tool = &tool;
            const bool as_it_is = holds(as_read, a);
            const criteria::Rows* const before = std::exchange(criteria::t_rows, &made.rows);
            const bool as_rows = criteria::of_place(world, made.terms[0].cond, pos, tool);
            const std::string rows = said(made.terms[0].cond);
            criteria::t_rows = before;
            ASSERT_EQ(as_rows, as_it_is) << text << "\n" << rows << "\n" << level.state(pos) << " in " << level.biome_here;
            ++(as_it_is ? yes : no);
        }
    }
    EXPECT_GT(yes, 2000u);
    EXPECT_GT(no, 2000u);
}

// ---------------------------------------------------------------------------- packs

namespace {

constexpr const char* kIcon = "\"icon\":{\"id\":\"minecraft:stick\"}";
// A criterion that nothing but a command meets.
constexpr const char* kNever = "\"criteria\":{\"a\":{\"trigger\":\"minecraft:impossible\"}}";

struct PackAdvancement : PackNumbers {
    Strings wrong;  // what was, "id: why"
    // The advancements of these packs, read as a `/reload` reads them behind `last`.
    std::shared_ptr<const Library> read(const Strings& packs, const Library* last = nullptr) {
        const Resources files = laid(packs);
        const Numbers numbers;
        Problems problems(files);
        auto out = std::make_shared<Library>();
        out->version = last ? last->version + 1 : 1;
        read_kinds_(Reading{files, numbers, problems, {}, last}, *out);
        wrong.clear();
        for (const auto& w : problems.all()) wrong.push_back(w.id + ": " + w.what);
        if (last) out->parts = parts_of(*last, *out);
        return out;
    }
    std::shared_ptr<const Set> of(const Strings& files) {
        put("a", files);
        return read({"a"})->advancements;
    }

  private:
    static void read_kinds_(const Reading& r, Library& out) {
        read_loot(r, out);
        read_advancements(r, out);
    }
};

std::string file(const std::string& id, const std::string& says) {
    const usize colon = id.find(':');
    return id.substr(0, colon) + "/advancement/" + id.substr(colon + 1) + ".json={" + says + "}";
}
std::string shown(const std::string& title, const std::string& more = "") {
    return "\"display\":{" + std::string(kIcon) + ",\"title\":" + title + ",\"description\":\"\"" + more + "}";
}
std::string asks(const std::string& trigger, const std::string& conditions) {
    return "\"criteria\":{\"a\":{\"trigger\":\"" + trigger + "\",\"conditions\":" + conditions + "}}";
}

}  // namespace

// Every trigger with every field its codec has, each read, each asked of what it is asked of, in words (`field:condition`).
TEST_F(PackAdvancement, EveryTriggerHasAllItsFields) {
    const std::string cow = "{\"type\":\"entity_properties\",\"entity\":\"this\",\"predicate\":{\"entity_type\":\"cow\"}}",
                      stick = "{\"items\":\"stick\"}", low = "{\"max\":3}",
                      stone = "{\"type\":\"match_block\",\"blocks\":\"stone\"}";
    const std::string type_cow = "Type{" + std::to_string(proto::gen::entity_type::kCow) + "}",
                      item_stick = "Item{" + std::to_string(proto::gen::item::kStick) + "}", three = "Number[-inf,3]";
    const auto of_it = [](u8 f, const std::string& what) { return std::to_string(f) + ":" + what; };
    const auto all = [](Strings terms) {
        std::sort(terms.begin(), terms.end());
        std::string out;
        for (const std::string& t : terms) out += (out.empty() ? "" : " & ") + t;
        return out;
    };
    namespace f = field;
    struct Case {
        std::string trigger, conditions, says;
    };
    const std::string damage =
        "{\"dealt\":{\"min\":1},\"taken\":{\"max\":2},\"blocked\":true,\"source_entity\":{\"entity_type\":\"cow\"},"
        "\"type\":{\"is_direct\":true,\"tags\":[{\"id\":\"#is_fire\",\"expected\":false}]}}";
    const std::vector<Case> kCases = {
        {"impossible", "{}", ""},
        {"player_killed_entity", "{\"entity\":" + cow + ",\"killing_blow\":{\"direct_entity\":{\"entity_type\":\"cow\"}}}",
         all({of_it(f::kEntity, type_cow), of_it(f::kBlow, "Direct(" + type_cow + ")")})},
        {"enter_block", "{\"blocks\":\"stone\"}", of_it(f::kState, "State{1}")},
        {"slide_down_block", "{\"blocks\":\"stone\"}", of_it(f::kState, "State{1}")},
        {"inventory_changed", "{\"items\":[" + stick + "],\"slots\":{\"full\":3,\"empty\":{\"max\":3},\"occupied\":{\"min\":3}}}",
         all({of_it(f::kItem, item_stick), of_it(f::kFull, "Number[3,3]"), of_it(f::kEmpty, three),
              of_it(f::kOccupied, "Number[3,inf]")})},
        {"inventory_changed", "{\"items\":[" + stick + ",{\"count\":2}]}",
         all({of_it(f::kHeld, item_stick), of_it(f::kHeld, "Beside")})},
        {"recipe_unlocked", "{\"recipes\":[\"stick\",\"torch\"]}",
         of_it(f::kRecipe, "Any(Named minecraft:stick, Named minecraft:torch)")},
        {"entity_hurt_player", "{\"damage\":{\"blocked\":false}}", of_it(f::kDamage, "Blocked 0")},
        {"enchanted_item", "{\"item\":" + stick + ",\"levels\":" + low + "}",
         all({of_it(f::kItem, item_stick), of_it(f::kLevels, three)})},
        {"filled_bucket", "{\"item\":" + stick + "}", of_it(f::kItem, item_stick)},
        {"brewed_potion", "{\"potion\":{\"potions\":\"swiftness\"}}", of_it(f::kPotion, "Beside")},
        {"construct_beacon", "{\"level\":" + low + "}", of_it(f::kNumber, three)},
        {"used_ender_eye", "{\"distance\":" + low + "}", of_it(f::kAway, "Number[-inf,9]")},
        {"summoned_entity", "{\"entity\":" + cow + "}", of_it(f::kEntity, type_cow)},
        {"bred_animals", "{\"parent\":" + cow + ",\"partner\":" + cow + ",\"child\":" + cow + "}",
         all({of_it(f::kParent, type_cow), of_it(f::kPartner, type_cow), of_it(f::kChild, type_cow)})},
        {"cured_zombie_villager", "{\"zombie\":" + cow + ",\"villager\":" + cow + "}",
         all({of_it(f::kEntity, type_cow), of_it(f::kVillager, type_cow)})},
        {"villager_trade", "{\"item\":" + stick + ",\"villager\":" + cow + "}",
         all({of_it(f::kItem, item_stick), of_it(f::kVillager, type_cow)})},
        {"item_durability_changed", "{\"item\":" + stick + ",\"durability\":" + low + ",\"delta\":{\"min\":-2}}",
         all({of_it(f::kItem, item_stick), of_it(f::kDurability, three), of_it(f::kDelta, "Number[-2,inf]")})},
        {"levitation", "{\"distance\":{\"y\":{\"min\":2}},\"duration\":" + low + "}",
         all({of_it(f::kDistance, "Far 0[2,inf]"), of_it(f::kDuration, three)})},
        {"changed_dimension", "{\"from\":\"overworld\",\"to\":\"the_end\"}",
         all({of_it(f::kFrom, "Dimension 0"), of_it(f::kTo, "Dimension 2")})},
        {"changed_dimension", "{\"to\":\"x:nowhere\"}", of_it(f::kTo, "Any()")},
        {"tame_animal", "{\"entity\":" + cow + "}", of_it(f::kEntity, type_cow)},
        {"placed_block", "{\"location\":" + stone + "}", of_it(f::kPlace, "BlockAt 2184{1}")},
        {"item_used_on_block", "{\"location\":{\"type\":\"match_tool\",\"predicate\":" + stick + "}}",
         of_it(f::kPlace, "Tool(" + item_stick + ")")},
        {"default_block_use", "{\"location\":" + stone + "}", of_it(f::kPlace, "BlockAt 2184{1}")},
        // (With what it was used is not told of that one: a tool is none.)
        {"default_block_use", "{\"location\":{\"type\":\"match_tool\"}}", of_it(f::kPlace, "Any()")},
        {"any_block_use",
         "{\"location\":{\"type\":\"location_check\",\"offsetY\":-1,\"predicate\":{\"block\":{\"blocks\":\"stone\"},\"light\":{"
         "\"light\":3}}}}",
         of_it(f::kPlace, "All(Beside, BlockAt 2168{1})")},
        {"allay_drop_item_on_block", "{\"location\":" + stone + "}", of_it(f::kPlace, "BlockAt 2184{1}")},
        {"consume_item", "{\"item\":" + stick + "}", of_it(f::kItem, item_stick)},
        {"used_totem", "{\"item\":" + stick + "}", of_it(f::kItem, item_stick)},
        {"shot_crossbow", "{\"item\":" + stick + "}", of_it(f::kItem, item_stick)},
        {"using_item", "{\"item\":" + stick + "}", of_it(f::kItem, item_stick)},
        {"effects_changed", "{\"effects\":{\"speed\":{}},\"source\":" + cow + "}",
         all({of_it(f::kEffects, "Effects 1{0}"), of_it(f::kSource, type_cow)})},
        {"effects_changed", "{\"effects\":{\"speed\":{\"amplifier\":2}}}", of_it(f::kEffects, "Beside")},
        {"fall_from_height",
         "{\"start_position\":{\"position\":{\"y\":{\"min\":9}},\"smokey\":true},\"distance\":{\"horizontal\":{\"max\":3}}}",
         all({of_it(f::kStart, "Height[9,inf]"), of_it(f::kStart, "Beside"), of_it(f::kDistance, "Far 1[-inf,9]")})},
        {"nether_travel", "{\"distance\":{\"x\":{\"max\":3}}}", of_it(f::kDistance, "Far 3[-inf,3]")},
        {"ride_entity_in_lava", "{\"distance\":{\"absolute\":{\"max\":3}}}", of_it(f::kDistance, "Far 2[-inf,9]")},
        {"fall_after_explosion", "{\"cause\":" + cow + ",\"distance\":{\"z\":{\"max\":3}}}",
         all({of_it(f::kCause, type_cow), of_it(f::kDistance, "Far 4[-inf,3]")})},
        {"fishing_rod_hooked", "{\"rod\":" + stick + ",\"entity\":" + cow + ",\"item\":" + stick + "}",
         all({of_it(f::kRod, item_stick), of_it(f::kHooked, type_cow), of_it(f::kItem, item_stick)})},
        {"channeled_lightning", "{\"victims\":[" + cow + "," + cow + "]}",
         all({of_it(f::kVictim, type_cow), of_it(f::kVictim, type_cow)})},
        {"spear_mobs", "{\"count\":3}", of_it(f::kNumber, "Number[3,inf]")},
        {"killed_by_arrow", "{\"victims\":[" + cow + "],\"unique_entity_types\":3,\"fired_from_weapon\":" + stick + "}",
         all({of_it(f::kVictim, type_cow), of_it(f::kNumber, "Number[3,3]"), of_it(f::kWeapon, item_stick)})},
        {"bee_nest_destroyed", "{\"blocks\":\"stone\",\"item\":" + stick + ",\"num_bees_inside\":3}",
         all({of_it(f::kState, "State{1}"), of_it(f::kItem, item_stick), of_it(f::kNumber, "Number[3,3]")})},
        {"target_hit", "{\"signal_strength\":3,\"projectile\":" + cow + "}",
         all({of_it(f::kNumber, "Number[3,3]"), of_it(f::kEntity, type_cow)})},
        {"player_generates_container_loot", "{\"loot_tables\":\"chests/igloo_chest\"}",
         of_it(f::kTable, "Named minecraft:chests/igloo_chest")},
        {"thrown_item_picked_up_by_entity", "{\"item\":" + stick + ",\"entity\":" + cow + "}",
         all({of_it(f::kItem, item_stick), of_it(f::kEntity, type_cow)})},
        {"thrown_item_picked_up_by_player", "{\"item\":" + stick + "}", of_it(f::kItem, item_stick)},
        {"player_interacted_with_entity", "{\"item\":" + stick + ",\"entity\":" + cow + "}",
         all({of_it(f::kItem, item_stick), of_it(f::kEntity, type_cow)})},
        {"player_sheared_equipment", "{\"entity\":" + cow + "}", of_it(f::kEntity, type_cow)},
        {"lightning_strike", "{\"lightning\":" + cow + ",\"bystander\":" + cow + "}",
         all({of_it(f::kLightning, type_cow), of_it(f::kEntity, type_cow)})},
        {"recipe_crafted", "{\"recipes\":\"stick\",\"ingredients\":[" + stick + "]}",
         all({of_it(f::kRecipe, "Named minecraft:stick"), of_it(f::kIngredient, item_stick)})},
        {"crafter_recipe_crafted", "{\"recipes\":\"stick\"}", of_it(f::kRecipe, "Named minecraft:stick")},
        {"kill_mob_near_sculk_catalyst", "{\"entity\":" + cow + "}", of_it(f::kEntity, type_cow)},
        {"entity_killed_player", "{\"entity\":" + cow + "}", of_it(f::kEntity, type_cow)},
        {"player_hurt_entity", "{\"entity\":" + cow + "}", of_it(f::kEntity, type_cow)},
    };
    Strings files;
    std::set<std::string> tried;
    for (usize i = 0; i < kCases.size(); ++i) {
        tried.insert(kCases[i].trigger);
        files.push_back(file("x:" + std::to_string(i), asks(kCases[i].trigger, kCases[i].conditions)));
        // (`player` is every one's, and comes last.)
        const std::string& c = kCases[i].conditions;
        files.push_back(file("x:p" + std::to_string(i),
                             asks(kCases[i].trigger, c == "{}" ? "{\"player\":" + cow + "}"
                                                               : c.substr(0, c.size() - 1) + ",\"player\":" + cow + "}")));
    }
    for (const char* bare :
         {"location", "slept_in_bed", "tick", "hero_of_the_village", "voluntary_exile", "started_riding", "avoid_vibration"})
        tried.insert(bare), files.push_back(file(std::string("x:") + bare, asks(bare, "{\"player\":" + cow + "}")));
    files.push_back(file("x:damage", asks("player_hurt_entity", "{\"damage\":" + damage + "}")));
    const std::shared_ptr<const Set> set = of(files);
    EXPECT_EQ(wrong, Strings{});
    ASSERT_TRUE(set);
    EXPECT_EQ(tried.size(), trigger::kCount);
    const Now now(set.get());
    const auto asked = [](const std::string& id) {
        const u32 a = advancement::find(id);
        EXPECT_NE(a, advancement::kNone) << id;
        return a == advancement::kNone ? std::string("none") : all_said(advancement::criteria(a).first);
    };
    for (usize i = 0; i < kCases.size(); ++i) {
        EXPECT_EQ(asked("x:" + std::to_string(i)), kCases[i].says) << kCases[i].trigger << " " << kCases[i].conditions;
        if (kCases[i].trigger == "impossible") continue;  // (it reads nothing)
        const std::string with = asked("x:p" + std::to_string(i));
        EXPECT_NE(with.find(of_it(f::kPlayer, type_cow)), std::string::npos) << kCases[i].trigger << ": " << with;
    }
    EXPECT_EQ(asked("x:tick"), of_it(f::kPlayer, type_cow));
    const std::string hit = asked("x:damage");
    for (const char* part : {"Blocked 1", "Dealt[1,inf]", "Taken[-inf,2]", "IsDirect 1", "DamageType 0{"})
        EXPECT_NE(hit.find(part), std::string::npos) << part << " in " << hit;
    EXPECT_NE(hit.find("Cause(" + type_cow + ")"), std::string::npos) << hit;
}

// By what one is found: a stack's item if it says one, whatever else it asks; a recipe by its name; a block that a player is in.
TEST_F(PackAdvancement, WhatOneIsFoundBy) {
    const std::shared_ptr<const Set> set = of({
        file("x:item", asks("inventory_changed", "{\"items\":[{\"items\":[\"stick\",\"torch\"]}]}")),
        file("x:more", asks("inventory_changed", "{\"items\":[{\"items\":\"stick\",\"count\":{\"min\":9}}]}")),
        file("x:any", asks("inventory_changed", "{\"items\":[{\"count\":{\"min\":9}}]}")),
        file("x:none", asks("inventory_changed", "{}")),
        file("x:two", asks("inventory_changed", "{\"items\":[{\"items\":\"stick\"},{\"items\":\"torch\"}]}")),
        file("x:recipe", asks("recipe_unlocked", "{\"recipes\":\"torch\"}")),
        file("x:in", asks("enter_block", "{\"state\":{\"waterlogged\":\"true\"}}")),
    });
    ASSERT_TRUE(set);
    EXPECT_EQ(wrong, Strings{});
    const Now now(set.get());
    const auto c = [](const char* id) { return static_cast<u16>(advancement::criteria(advancement::find(id)).first); };
    const auto has = [](std::span<const u16> all, u16 one) { return std::find(all.begin(), all.end(), one) != all.end(); };
    const u32 stick = proto::gen::item::kStick, torch = proto::gen::item::kTorch, stone = proto::gen::item::kStone;
    EXPECT_TRUE(has(criteria::of_item(stick), c("x:item")) && has(criteria::of_item(torch), c("x:item")));
    EXPECT_FALSE(has(criteria::of_item(stone), c("x:item")));
    EXPECT_FALSE(criteria::rows().criteria[c("x:item")].asks);
    EXPECT_TRUE(has(criteria::of_item(stick), c("x:more")) && criteria::rows().criteria[c("x:more")].asks);
    EXPECT_FALSE(has(criteria::of_item(torch), c("x:more")));
    EXPECT_TRUE(has(criteria::rows().of_any_item, c("x:any")));
    EXPECT_EQ(criteria::rows().of_any_item.size(), 1u);
    const auto walked = criteria::of_trigger(trigger::kInventoryChanged);
    EXPECT_TRUE(has(walked, c("x:none")) && has(walked, c("x:two")) && !has(walked, c("x:any")) && !has(walked, c("x:more")));
    EXPECT_TRUE(has(criteria::of_recipe(find_recipe("minecraft:torch"), "minecraft:torch"), c("x:recipe")));
    EXPECT_TRUE(criteria::of_recipe(kNoRecipe, "x:nothing").empty());
    // (Every state of any block that holds water: of a chest, not of stone.)
    EXPECT_FALSE(criteria::in(criteria::rows().entered, 1));
    EXPECT_TRUE(criteria::any_of_set(criteria::rows().entered, [](u32 s) {
        return world::block_of(static_cast<world::BlockState>(s)) == world::find_block("minecraft:chest");
    }));
    EXPECT_FALSE(criteria::in(criteria::rows().entered, world::block_info(world::find_block("minecraft:chest")).default_state));
}

// The trees: an advancement of a pack's below one of the jar's, one whose parent there is not, two that are each other's.
TEST_F(PackAdvancement, WhoStandsInNoTreeIsThereAllTheSame) {
    const std::shared_ptr<const Set> set = of({
        file("x:below", "\"parent\":\"minecraft:story/root\"," + shown("\"Mine\"") + "," + kNever),
        file("x:lost", "\"parent\":\"x:nobody\"," + shown("\"Lost\"") + "," + kNever),
        file("x:lost_too", std::string("\"parent\":\"x:lost\",") + kNever),
        file("x:one", std::string("\"parent\":\"x:other\",") + kNever),
        file("x:other", std::string("\"parent\":\"x:one\",") + kNever),
        file("x:root", shown("\"Root\"", ",\"background\":\"x:gui/stone\"") + "," + kNever),
    });
    ASSERT_TRUE(set);
    EXPECT_EQ(wrong, Strings{});
    const Now now(set.get());
    EXPECT_EQ(advancement::tables().count, gen::kCount + 6);
    EXPECT_EQ(advancement::tables().trees, gen::kRoots + 1);
    const u32 below = advancement::find("x:below"), root = advancement::find("minecraft:story/root");
    EXPECT_EQ(advancement::parent(below), root);
    const auto under = advancement::below(root);
    EXPECT_NE(std::find(under.begin(), under.end(), below), under.end());
    for (const char* id : {"x:lost", "x:lost_too", "x:one", "x:other"}) {
        const u32 a = advancement::find(id);
        ASSERT_NE(a, advancement::kNone) << id;
        EXPECT_EQ(advancement::parent(a), advancement::kNone) << id;
        EXPECT_TRUE(advancement::below(a).empty()) << id;
        EXPECT_EQ(set->rows[a].root, advancement::kNone) << id;
    }
    // ...is met, and nobody is shown it: "node = this.tree.get(advancement); if (node != null)".
    server::Advancements mine;
    EXPECT_EQ(mine.award(advancement::criteria(advancement::find("x:lost")).first, 1000), server::Advancements::Award::kDone);
    server::Advancements::News news;
    EXPECT_FALSE(mine.news(news));
    EXPECT_FALSE(mine.select_tab(advancement::find("x:lost")));
    EXPECT_EQ(mine.award(advancement::criteria(below).first, 1000), server::Advancements::Award::kDone);
    ASSERT_TRUE(mine.news(news));
    EXPECT_NE(std::find(news.added.begin(), news.added.end(), below), news.added.end());
    // Its name, as it is announced: what the title says of itself stays.
    EXPECT_EQ(advancement::name(below).plain(), "[Mine]");
    EXPECT_EQ(advancement::name(advancement::find("x:one")).plain(), "x:one");
}

// A tree as deep as somebody writes it: nothing is a call inside a call.
TEST_F(PackAdvancement, ATreeMayBeDeep) {
    constexpr u32 kDeep = 20000;
    Strings files{file("x:0", shown("\"0\"", ",\"background\":\"x:a\"") + "," + kNever)};
    for (u32 i = 1; i < kDeep; ++i)
        files.push_back(
            file("x:" + std::to_string(i), "\"parent\":\"x:" + std::to_string(i - 1) + "\"," + shown("\"\"") + "," + kNever));
    const std::shared_ptr<const Set> set = of(files);
    ASSERT_TRUE(set);
    const Now now(set.get());
    const std::span<const u8> last = advancement::wire(advancement::find("x:" + std::to_string(kDeep - 1)));
    proto::Reader r(last.data() + last.size() - 8, 8);  // (where it is drawn is the end of it)
    EXPECT_EQ(r.f32(), static_cast<float>(kDeep - 1));
    EXPECT_EQ(r.f32(), 0.0f);
}

// A gift of every kind, which only a pack's has: what must be there - a table - is asked for as it is read, and what need not be
// - a recipe, the function - is kept by its name. Two that give nothing have none.
TEST_F(PackAdvancement, WhatOneGives) {
    const auto gives = [](const std::string& what) { return std::string(kNever) + ",\"rewards\":{" + what + "}"; };
    const std::shared_ptr<const Set> set = of({
        "x/loot_table/t.json={\"pools\":[]}",
        file("x:all", gives("\"experience\":-7,\"loot\":[\"x:t\",{\"pools\":[]}],\"recipes\":[\"stick\",\"x:nobodys\"],"
                            "\"function\":\"x:none/such\"")),
        file("x:function", gives("\"function\":\"f\"")),
        file("x:points", gives("\"experience\":3")),
        file("x:empty", gives("")),
    });
    ASSERT_TRUE(set);
    EXPECT_EQ(wrong, Strings{});
    const Now now(set.get());
    const auto gift = [&](const char* id) -> const Set::Gift* {
        const u16 at = set->rows[advancement::find(id)].gives;
        return at == gen::kNone ? nullptr : &set->gifts[at];
    };
    const Set::Gift* const all = gift("x:all");
    ASSERT_TRUE(all);
    ASSERT_EQ(all->loot.size(), 2u);
    EXPECT_EQ(all->loot[0].name, "x:t");
    EXPECT_EQ(all->loot[1].name, "");
    EXPECT_EQ(all->recipes, (Strings{"minecraft:stick", "x:nobodys"}));
    EXPECT_EQ(all->function, "x:none/such");
    EXPECT_EQ(advancement::reward(advancement::find("x:all")).experience, -7);
    ASSERT_TRUE(gift("x:function"));
    EXPECT_EQ(gift("x:function")->function, "minecraft:f");
    EXPECT_FALSE(gift("x:points"));
    EXPECT_EQ(advancement::reward(advancement::find("x:points")).experience, 3);
    EXPECT_FALSE(gift("x:empty"));
}

// What is announced of one whose title has parts of its own (`extra`, or a list): in its tooltip they stand ahead of the line
// with the description - "mergeStyles(title.copy(), ...).append("\n").append(description)".
TEST_F(PackAdvancement, ATitleThatHasPartsKeepsThem) {
    const std::shared_ptr<const Set> set = of({
        file("x:parts", shown("{\"translate\":\"biome.minecraft.taiga\",\"extra\":[\" \",{\"text\":\"Farmer\",\"bold\":true}]}",
                              ",\"background\":\"x:a\"") +
                            "," + kNever),
        file("x:list",
             shown("[\"One\",\" and \",{\"text\":\"two\",\"color\":\"red\"}]", ",\"background\":\"x:a\"") + "," + kNever),
        file("x:words", shown("[\"a\",\"b\",\"c\"]", ",\"background\":\"x:a\"") + "," + kNever),
    });
    ASSERT_TRUE(set);
    EXPECT_EQ(wrong, Strings{});
    const Now now(set.get());
    const auto tooltip = [](const char* id) {  // chat.square_brackets, with [0], hover_event, value
        base::ByteBuf out;
        advancement::name(advancement::find(id)).encode(out);
        nbt::Doc doc;
        EXPECT_EQ(doc.parse({out.data, out.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        Strings parts;
        for (const nbt::Tag title : doc.root().get("with").elements())
            for (const nbt::Tag e : title.get("hover_event").get("value").get("extra").elements())
                parts.push_back(e.type == nbt::kString ? std::string(e.str())
                                                       : std::string(e.get("text").str()) + (e.get("bold") ? "!" : "") +
                                                             (e.get("color") ? " " + std::string(e.get("color").str()) : ""));
        return parts;
    };
    EXPECT_EQ(tooltip("x:parts"), (Strings{" ", "Farmer!", "\n", ""}));
    EXPECT_EQ(tooltip("x:list"), (Strings{" and ", "two red", "\n", ""}));
    EXPECT_EQ(tooltip("x:words"), (Strings{"b", "c", "\n", ""}));
}

// Which advancements somebody has made is asked by number, the names are looked up as the pack is read: of one that there is
// not the answer is no, whichever way round it is asked. What asks for nothing else has a way of its own.
TEST_F(PackAdvancement, WhatOneHasMadeGoesByNumber) {
    const auto of_player = [](const std::string& advancements, const std::string& more = "") {
        return "{\"player\":{\"type\":\"entity_properties\",\"entity\":\"this\",\"predicate\":{\"type_specific/player\":{"
               "\"advancements\":" +
               advancements + more + "}}}}";
    };
    const std::shared_ptr<const Set> set = of({
        file("x:two", "\"criteria\":{\"p\":{\"trigger\":\"impossible\"},\"q\":{\"trigger\":\"impossible\"}}"),
        file("x:done", asks("tick", of_player("{\"x:two\":true,\"story/root\":false}"))),
        file("x:met", asks("tick", of_player("{\"x:two\":{\"q\":true,\"p\":false}}"))),
        file("x:none", asks("tick", of_player("{\"x:nobody\":false}"))),
        file("x:no_such", asks("tick", of_player("{\"x:two\":{\"r\":false}}"))),
        file("x:more", asks("tick", of_player("{\"x:two\":true}", ",\"level\":{\"min\":3}"))),
        file("x:there", asks("tick", of_player("{\"x:two\":{}}"))),
        file("x:not", asks("location",
                           "{\"player\":{\"type\":\"inverted\",\"term\":{\"type\":\"entity_properties\",\"entity\":"
                           "\"this\",\"predicate\":{\"type_specific/player\":{\"advancements\":{\"x:two\":true}}}}}}")),
    });
    ASSERT_TRUE(set);
    EXPECT_EQ(wrong, Strings{});
    const Now now(set.get());
    const auto c = [](const char* id) { return static_cast<u16>(advancement::criteria(advancement::find(id)).first); };
    EXPECT_EQ(all_said(c("x:done")), "0:All(Done 0 minecraft:story/root, Done 1 x:two)");
    EXPECT_EQ(all_said(c("x:met")), "0:All(Met 0 x:two p, Met 1 x:two q)");
    EXPECT_EQ(all_said(c("x:none")), "0:Any()");
    EXPECT_EQ(all_said(c("x:no_such")), "0:Any()");
    EXPECT_EQ(all_said(c("x:more")), "0:All(Beside, Done 1 x:two)");
    EXPECT_EQ(all_said(c("x:there")), "0:Beside");
    EXPECT_EQ(all_said(c("x:not")), "0:Not(Done 1 x:two)");
    // ...and by their own way: not one of the jar's is, and none that asks for something besides.
    EXPECT_EQ(listed(criteria::of_advanced(trigger::kTick)),
              (std::vector<u16>{c("x:done"), c("x:met"), c("x:no_such"), c("x:none")}));
    EXPECT_EQ(listed(criteria::of_advanced(trigger::kLocation)), std::vector<u16>{c("x:not")});
    const std::vector<u16> walked = listed(criteria::of_trigger(trigger::kTick));
    for (const char* id : {"x:more", "x:there"})
        EXPECT_TRUE(std::find(walked.begin(), walked.end(), c(id)) != walked.end()) << id;
    EXPECT_TRUE(std::find(walked.begin(), walked.end(), c("x:done")) == walked.end());

    // A player is to be asked once, and again when any of its advancements is another: made, met, taken back.
    server::Advancements mine;
    EXPECT_TRUE(mine.to_be_asked(trigger::kTick));
    EXPECT_FALSE(mine.to_be_asked(trigger::kTick));
    EXPECT_TRUE(mine.to_be_asked(trigger::kLocation));
    EXPECT_EQ(mine.award(c("x:two"), 5), server::Advancements::Award::kMet);
    EXPECT_TRUE(mine.to_be_asked(trigger::kTick) && !mine.to_be_asked(trigger::kTick) && mine.to_be_asked(trigger::kLocation));
    EXPECT_EQ(mine.award(c("x:two"), 5), server::Advancements::Award::kNothing);
    EXPECT_FALSE(mine.to_be_asked(trigger::kTick));
    EXPECT_TRUE(mine.revoke(c("x:two")));
    EXPECT_TRUE(mine.to_be_asked(trigger::kTick));
    // (...any that one of them asks about: what takes itself back with every tick is none.)
    EXPECT_EQ(mine.award(c("x:more"), 5), server::Advancements::Award::kDone);
    EXPECT_FALSE(mine.to_be_asked(trigger::kTick));
    EXPECT_EQ(mine.award(static_cast<u16>(advancement::criteria(advancement::find("minecraft:story/root")).first), 5),
              server::Advancements::Award::kDone);
    EXPECT_TRUE(mine.to_be_asked(trigger::kTick));
}

// A hundred and twenty-five criteria that each want one thing of the same villager, as a popular pack has them of a trade: it is
// saved once, all of them are answered, and there is most of the purse left. Of what an empty purse was asked nothing is known.
TEST_F(PackAdvancement, OneIsSavedOnceForAllThatAsk) {
    struct Counted : LootWorld {
        u32 times = 0;
        bool entity_tag(u32 who, base::ByteBuf& out) override {
            ++times;
            const usize before = out.len;
            return work->pay(cost::kSaved) && LootWorld::entity_tag(who, out) &&
                   work->pay(static_cast<i64>(out.len - before) / 8);  // (as Game::Tables::Level does)
        }
    };
    Counted level;
    std::string offers;
    for (u32 i = 0; i < 40; ++i)
        offers +=
            std::string(i ? "," : "") + "{buy:{id:'minecraft:emerald',count:" + std::to_string(i + 1) +
            "},sell:{id:'minecraft:enchanted_book',count:1,components:{'minecraft:stored_enchantments':{'minecraft:mending':1}}}"
            ",uses:0,maxUses:12,priceMultiplier:0.05f,xp:1}";
    level.all[0].type = proto::gen::entity_type::kVillager;
    level.all[0].tag =
        "{VillagerData:{type:'minecraft:plains',profession:'minecraft:farmer',level:3},Offers:{Recipes:[" + offers + "]}}";
    std::vector<LootCondition> asked;
    for (u32 i = 0; i < 125; ++i) {
        const std::vector<u8> tag =
            tag_of("{type:'entity_properties',entity:'this',predicate:{nbt:\"{VillagerData:{profession:'minecraft:" +
                   std::string(i % 5 ? "mason" : "farmer") + "',level:" + std::to_string(i % 3 + 1) + "}}\"}}");
        nbt::Doc doc;
        ASSERT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        std::string why;
        ASSERT_TRUE(read_loot_condition(doc.root(), asked.emplace_back(), why)) << why;
    }
    Script script;
    LootContext ctx{level, script.draws()};
    ctx.of(LootTarget::kThis) = 0;
    LootWork purse{kWorkOfTheGame};
    level.work = &purse, level.keeps = true;
    u32 yes = 0;
    for (const LootCondition& c : asked) yes += holds(c, ctx);
    EXPECT_EQ(yes, 8u);  // (every fifth is a farmer's, every third of those of level 3)
    EXPECT_EQ(level.times, 1u);
    EXPECT_FALSE(purse.spent);
    EXPECT_GT(purse.left, kWorkOfTheGame / 2);
    level.keeps = false;
    EXPECT_TRUE(holds(asked[5], ctx) && holds(asked[5], ctx));  // (a command's level saves anew: things change as it goes)
    EXPECT_EQ(level.times, 3u);
    // (...and it is spent, whatever it says: what looks at `spent` is Game::Criteria::World::met_by.)
    Counted another;
    another.all[0] = level.all[0];
    LootContext poor{another, script.draws()};
    poor.of(LootTarget::kThis) = 0;
    purse = {50}, another.work = &purse, another.keeps = true;
    EXPECT_FALSE(holds(asked[5], poor));
    EXPECT_TRUE(purse.spent);
}

// "one of nothing" is met by nothing: whoever has all its criteria has not done it - few of them or many -, and a client is told
// of it as it is.
TEST_F(PackAdvancement, OneThatAsksForOneOfNothingIsNeverDone) {
    std::string many, all;
    for (u32 i = 0; i < 70; ++i) {
        many += (i ? "," : "") + ("\"c" + std::to_string(i) + "\":{\"trigger\":\"impossible\"}");
        all += (i ? "," : "") + ("[\"c" + std::to_string(i) + "\"]");
    }
    const std::shared_ptr<const Set> set = of({
        file("x:few", std::string(kNever) + ",\"requirements\":[[\"a\"],[]]"),
        file("x:many", "\"criteria\":{" + many + "},\"requirements\":[" + all + ",[]]"),
    });
    ASSERT_TRUE(set);
    EXPECT_EQ(wrong, Strings{});
    const Now now(set.get());
    server::Advancements mine;
    for (const char* id : {"x:few", "x:many"}) {
        const u32 a = advancement::find(id);
        const advancement::Range criteria = advancement::criteria(a);
        for (u32 c = criteria.first; c < criteria.first + criteria.count; ++c)
            ASSERT_EQ(mine.award(c, 5), server::Advancements::Award::kMet) << id << " " << c;
        EXPECT_FALSE(mine.done(a)) << id;
        EXPECT_TRUE(mine.begun(a)) << id;
    }
    // (id, no parent, no display, the lists: two, of one name and of none, no telemetry; where it is drawn: nowhere)
    const std::span<const u8> few = advancement::wire(advancement::find("x:few"));
    EXPECT_EQ(std::vector<u8>(few.begin(), few.end()),
              (std::vector<u8>{5, 'x', ':', 'f', 'e', 'w', 0, 0, 2, 1, 1, 'a', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
}

// More criteria than a word has bits, and lists of them.
TEST_F(PackAdvancement, AnAdvancementOfAHundredCriteria) {
    std::string criteria, first, rest;
    for (u32 i = 0; i < 100; ++i) {
        const std::string name = "\"c" + std::to_string(i) + "\"";
        criteria += (i ? "," : "") + name + ":{\"trigger\":\"impossible\"}";
        (i < 70 ? first : rest) += std::string(i == 0 || i == 70 ? "" : ",") + name;
    }
    const std::shared_ptr<const Set> set = of({
        file("x:all", "\"criteria\":{" + criteria + "}"),
        file("x:one_of_each", "\"criteria\":{" + criteria + "},\"requirements\":[[" + first + "],[" + rest + "]]"),
    });
    ASSERT_TRUE(set);
    EXPECT_EQ(wrong, Strings{});
    const Now now(set.get());
    using Award = server::Advancements::Award;
    server::Advancements mine;
    const advancement::Range all = advancement::criteria(advancement::find("x:all"));
    ASSERT_EQ(all.count, 100u);
    const u64 heard = mine.listens();
    for (u32 c = 0; c < 99; ++c) ASSERT_EQ(mine.award(all.first + c, 5), Award::kMet) << c;
    EXPECT_EQ(mine.award(all.first + 50, 5), Award::kNothing);
    EXPECT_EQ(mine.award(all.first + 99, 5), Award::kDone);
    EXPECT_TRUE(mine.revoke(all.first + 70));
    EXPECT_FALSE(mine.done(advancement::of(all.first)));
    EXPECT_TRUE(mine.listening(all.first + 70) && !mine.listening(all.first + 71));
    const advancement::Range two = advancement::criteria(advancement::find("x:one_of_each"));
    EXPECT_EQ(mine.award(two.first + 69, 5), Award::kMet);
    EXPECT_TRUE(mine.listening(two.first + 68));  // (one is enough of a list, and all are heard until it is done)
    EXPECT_EQ(mine.award(two.first + 70, 5), Award::kDone);
    EXPECT_FALSE(mine.listening(two.first + 68));
    EXPECT_EQ(mine.listens(), heard);
}

// What is wrong is said of its file, and the others are there.
TEST_F(PackAdvancement, WhatIsWrongWithOne) {
    const std::string background = ",\"background\":\"x:a\"";
    const std::vector<std::pair<std::string, std::string>> kWrong = {
        {"\"parent\":\"x:y\"", "No key criteria"},
        {"\"criteria\":{}", "cannot be empty"},
        {"\"criteria\":{\"a\":{}}", "No key trigger"},
        {asks("x:mine", "{}"), "Unknown trigger 'x:mine'"},
        {asks("recipe_unlocked", "{}"), "No key recipes"},
        {asks("recipe_unlocked", "{\"recipes\":\"x:none\"}"), "Unknown recipe 'x:none'"},
        {asks("player_generates_container_loot", "{\"loot_tables\":\"x:none\"}"), "Unknown loot table 'x:none'"},
        {asks("tick", "{\"player\":\"x:none\"}"), "Unknown predicate 'x:none'"},
        {asks("tick", "{\"player\":{\"type\":\"x:none\"}}"), "Unknown type of condition 'x:none'"},
        {asks("consume_item", "{\"item\":{\"items\":\"x:none\"}}"), "x:none"},
        {asks("spear_mobs", "{\"count\":0}"), "must be positive"},
        {asks("construct_beacon", "{\"level\":{\"min\":3,\"max\":2}}"), "Swapped bounds"},
        {shown("\"\"") + "," + kNever, "Visible advancement roots must have background"},
        {"\"parent\":\"minecraft:story/root\"," + shown("\"\"", background) + "," + kNever,
         "Only advancement roots can have background"},
        {"\"display\":{\"title\":\"\",\"description\":\"\"}," + std::string(kNever), "No key icon"},
        {"\"display\":{\"icon\":{\"id\":\"x:none\"},\"title\":\"\",\"description\":\"\"}," + std::string(kNever), "Not an item"},
        {"\"display\":{" + std::string(kIcon) + ",\"title\":{\"x\":1},\"description\":\"\"}," + kNever,
         "Not a text component: title"},
        {shown("\"\"", background + ",\"frame\":\"wide\"") + "," + kNever, "wide"},
        {shown("\"\"", background + ",\"hidden\":1") + "," + kNever, "Not a boolean"},
        {std::string(kNever) + ",\"requirements\":[[\"b\"]]", "Missing: [a]. Unknown: [b]"},
        {std::string(kNever) + ",\"requirements\":[]", "Missing: [a]. Unknown: []"},
        {std::string(kNever) + ",\"rewards\":{\"loot\":\"x:none\"}", "Unknown loot table 'x:none'"},
        {std::string(kNever) + ",\"rewards\":{\"experience\":\"many\"}", "Not a number"},
        {std::string(kNever) + ",\"rewards\":{\"function\":\"A B\"}", "Not a valid resource location"},
        {std::string(kNever) + ",\"rewards\":{\"recipes\":[1]}", "Not a valid resource location"},
        {"\"criteria\":{\"" + std::string(11000, 'n') + "\":{\"trigger\":\"impossible\"}}", "longer than a client reads"},
    };
    Strings files{file("x:good", kNever)};
    for (usize i = 0; i < kWrong.size(); ++i) files.push_back(file("x:w" + std::to_string(100 + i), kWrong[i].first));
    const std::shared_ptr<const Set> set = of(files);
    ASSERT_TRUE(set);
    ASSERT_EQ(wrong.size(), kWrong.size());
    for (usize i = 0; i < kWrong.size(); ++i) {
        EXPECT_TRUE(wrong[i].starts_with("x:w" + std::to_string(100 + i) + ": ")) << wrong[i];
        EXPECT_NE(wrong[i].find(kWrong[i].second), std::string::npos)
            << wrong[i].substr(0, 300) << "\nwanted: " << kWrong[i].second;
    }
    EXPECT_EQ(set->tables.count, gen::kCount + 1);
}

// One of the jar's recipes is taken by a filter, and an advancement of the jar's holds it: "Unbound values in registry", and no
// reload. That is asked of packs too that touch no advancement; and is none if the advancement goes with it.
TEST_F(PackAdvancement, AFilterOverARecipeThatOneAsksFor) {
    put("a", {}, "^recipe/torch\\\\.json");
    EXPECT_FALSE(read({"a"})->advancements);
    ASSERT_EQ(wrong.size(), 1u);
    EXPECT_NE(wrong[0].find("Unbound values in registry ResourceKey[minecraft:root / minecraft:recipe]: [minecraft:torch]"),
              std::string::npos)
        << wrong[0];
    // (...all of them, and the log is no book.)
    put("b", {}, "^recipe/");
    EXPECT_FALSE(read({"b"})->advancements);
    ASSERT_EQ(wrong.size(), 1u);
    EXPECT_NE(wrong[0].find(" more]"), std::string::npos) << wrong[0];
    EXPECT_LT(wrong[0].size(), 2000u);
    // A pack that has recipes of its own and takes none.
    put("c", {"x/recipe/mine.json={\"type\":\"crafting_shapeless\",\"ingredients\":[\"stick\"],\"result\":{\"id\":\"stone\"}}"});
    EXPECT_FALSE(read({"c"})->advancements);
    EXPECT_EQ(wrong, Strings{});
    // One that has an advancement as well: whoever names the recipe says so itself.
    put("d", {file("x:good", kNever), file("x:mine", asks("recipe_unlocked", "{\"recipes\":\"x:mine\"}"))},
        "^recipe/torch\\\\.json");
    EXPECT_TRUE(read({"c", "d"})->advancements);
    ASSERT_EQ(wrong.size(), 1u);
    EXPECT_EQ(wrong[0], "minecraft:recipes/decorations/torch: criteria.has_the_recipe: Unknown recipe 'minecraft:torch'");
    put("e", {}, "^(advancement/recipes/decorations|recipe)/torch\\\\.json");
    EXPECT_TRUE(read({"e"})->advancements);
    EXPECT_EQ(wrong, Strings{});
}

// What a pack has of a kind that nobody here reads yet is no mistake of who names it: such an advancement is left out, and the
// others are there. Of a name that nobody has it is one.
TEST_F(PackAdvancement, OneThatNamesWhatIsNotReadYet) {
    if (kind_named("trim_pattern")->read() || kind_named("worldgen/biome")->read()) GTEST_SKIP() << "they are read now";
    const auto in = [](const char* biome) {
        return asks("location",
                    "{\"player\":{\"type\":\"entity_properties\",\"entity\":\"this\",\"predicate\":{\"location\":{\"biomes\":\"" +
                        std::string(biome) + "\"}}}}");
    };
    const std::shared_ptr<const Set> set = of({
        "x/worldgen/biome/mine.json",
        "x/trim_pattern/mine.json",
        file("x:in_it", in("x:mine")),
        file("x:in_none", in("x:nobodys")),
        file("x:good", kNever),
        file("x:worn",
             "\"display\":{\"icon\":{\"id\":\"iron_helmet\",\"count\":1,\"components\":{\"trim\":{\"pattern\":\"x:mine\","
             "\"material\":"
             "\"iron\"}}},\"title\":\"\",\"description\":\"\",\"background\":\"x:a\"}," +
                 std::string(kNever)),
    });
    ASSERT_TRUE(set);
    ASSERT_EQ(wrong.size(), 1u);
    EXPECT_NE(wrong[0].find("x:nobodys"), std::string::npos) << wrong[0];
    const Now now(set.get());
    EXPECT_EQ(advancement::find("x:in_it"), advancement::kNone);
    EXPECT_NE(advancement::find("x:good"), advancement::kNone);
    EXPECT_NE(advancement::find("x:worn"), advancement::kNone);  // (its helmet is shown as it is made)
}

// What none of them says by itself: more than there are numbers for, more than a client is told at once.
TEST_F(PackAdvancement, TooManyOfThem) {
    Strings files;
    std::string criteria;
    for (u32 i = 0; i < 9000; ++i) criteria += (i ? ",\"" : "\"") + std::to_string(i) + "\":{\"trigger\":\"impossible\"}";
    for (u32 i = 0; i < 7; ++i) files.push_back(file("x:" + std::to_string(i), "\"criteria\":{" + criteria + "}"));
    EXPECT_FALSE(of(files));
    ASSERT_EQ(wrong.size(), 1u);
    EXPECT_NE(wrong[0].find("counts to 65534"), std::string::npos) << wrong[0];

    files.clear();
    const std::string title = "\"" + std::string(60000, 't') + "\"";
    for (u32 i = 0; i < 150; ++i)
        files.push_back(file("x:" + std::to_string(i), shown(title, ",\"background\":\"x:a\"") + "," + kNever));
    EXPECT_FALSE(of(files));
    ASSERT_EQ(wrong.size(), 1u);
    EXPECT_NE(wrong[0].find("than a client can be told at once"), std::string::npos) << wrong[0];
}

// A `/reload` that finds the same files hands on what there was; one that finds others makes it anew, and none at all is the
// jar's.
TEST_F(PackAdvancement, TheSameFilesAreTheSameAdvancements) {
    put("a", {file("x:a", kNever), "x/function/f.mcfunction=say a"});
    const auto first = read({"a"});
    ASSERT_TRUE(first->advancements);
    put("a", {file("x:a", kNever), "x/function/f.mcfunction=say b"});
    const auto again = read({"a"}, first.get());
    EXPECT_EQ(again->advancements, first->advancements);
    EXPECT_EQ(again->parts, first->parts);
    put("a", {file("x:a", std::string(kNever) + ",\"rewards\":{\"experience\":1}")});
    const auto other = read({"a"}, first.get());
    EXPECT_NE(other->advancements, first->advancements);
    EXPECT_NE(other->parts, first->parts);
    // (A name that is in none of its files may be another by now: then it is read again.)
    put("a", {"x/predicate/p.json={\"type\":\"killed_by_player\"}", file("x:a", asks("tick", "{\"player\":\"x:p\"}"))});
    const auto named = read({"a"});
    ASSERT_TRUE(named->advancements);
    EXPECT_NE(read({"a"}, named.get())->advancements, named->advancements);
    // A pack that says nothing of the kind.
    put("b", {"x/function/f.mcfunction=say a"});
    EXPECT_FALSE(read({"b"}, first.get())->advancements);
    // One of the jar's that a filter takes away.
    put("c", {}, "advancement/story/.*");
    const auto less = read({"c"});
    ASSERT_TRUE(less->advancements);
    const Now now(less->advancements.get());
    EXPECT_EQ(advancement::find("minecraft:story/root"), advancement::kNone);
    EXPECT_NE(advancement::find("minecraft:end/root"), advancement::kNone);
}

// ---------------------------------------------------------------------------- a player's

// What was earned goes by names from one set to another and into a file: one of the jar's by the key that it has there, a pack's
// by what it is called - and is forgotten with it.
TEST_F(PackAdvancement, ProgressGoesByName) {
    using namespace nbt_bytes;
    const std::shared_ptr<const Set> set = of({
        file("x:mine", "\"criteria\":{\"a\":{\"trigger\":\"tick\"},\"b\":{\"trigger\":\"impossible\"}}"),
        // (one of the jar's as a pack has it: a criterion it knows, and another)
        "minecraft/advancement/story/mine_stone.json={\"parent\":\"story/"
        "root\",\"criteria\":{\"get_stone\":{\"trigger\":\"impossible\"},"
        "\"more\":{\"trigger\":\"impossible\"}}}",
    });
    ASSERT_TRUE(set);
    const auto c = [](const char* id, const char* name) { return advancement::criterion(advancement::find(id), name); };
    const auto saved = [](const server::Advancements& a) {
        base::ByteBuf out;
        a.save(out);
        return Bytes(out.data, out.data + out.len);
    };
    // Without packs: earned as ever, and written as ever.
    server::Advancements mine;
    mine.award(c("minecraft:story/mine_stone", "get_stone"), 5'000);
    mine.award(c("minecraft:end/root", "entered_end"), 6'500);
    const Bytes before = saved(mine);
    ASSERT_EQ(before.size(), 1u + 4 + 2 * 12);
    EXPECT_EQ(before[0], 1);

    Bytes written;
    {
        const Now now(set.get());
        EXPECT_TRUE(mine.renumber());
        EXPECT_FALSE(mine.renumber());
        EXPECT_TRUE(mine.to_be_told_all());
        EXPECT_TRUE(mine.met(c("minecraft:story/mine_stone", "get_stone")));
        EXPECT_FALSE(mine.met(c("minecraft:story/mine_stone", "more")));
        EXPECT_FALSE(mine.done(advancement::find("minecraft:story/mine_stone")));  // (it asks for more now)
        EXPECT_TRUE(mine.done(advancement::find("minecraft:end/root")));
        EXPECT_EQ(mine.met_at(c("minecraft:end/root", "entered_end")), 6'000);
        EXPECT_EQ(saved(mine), before);  // (nothing of a pack's: a file of version 1)

        EXPECT_TRUE(mine.listening(c("x:mine", "a")));
        mine.award(c("x:mine", "a"), 9'999);
        mine.award(c("minecraft:story/mine_stone", "more"), 10'000);
        written = saved(mine);
        const Bytes keyed(written.begin() + 1, written.begin() + 5 + 2 * 12);
        EXPECT_EQ(written[0], 2);
        EXPECT_EQ(keyed, Bytes(before.begin() + 1, before.end()));
        const auto name = [](std::string_view s) { return Bytes{static_cast<u8>(s.size())} + raw(s); };
        // By the numbers of the advancements, which are by the path of their ids: "mine", then "story/mine_stone".
        EXPECT_EQ(Bytes(written.begin() + 5 + 2 * 12, written.end()), Bytes{2} + name("x:mine") + Bytes{1} + name("a") + be64(9) +
                                                                          name("minecraft:story/mine_stone") + Bytes{1} +
                                                                          name("more") + be64(10));
        server::Advancements back;
        ASSERT_TRUE(back.load(written));
        EXPECT_TRUE(back.met(c("x:mine", "a")) && back.met(c("minecraft:story/mine_stone", "more")));
        EXPECT_TRUE(back.done(advancement::find("minecraft:story/mine_stone")));
        EXPECT_EQ(saved(back), written);
        // A file that ends too soon, or says more than it has, is none.
        for (const usize n : {written.size() - 1, written.size() - 9, usize{30}, usize{4}})
            EXPECT_FALSE(server::Advancements().load(std::span(written).first(n))) << n;
        EXPECT_FALSE(server::Advancements().load(written + Bytes{0}));
    }
    // The pack has gone: what was its own is forgotten, what was the jar's is there.
    server::Advancements without;
    ASSERT_TRUE(without.load(written));
    EXPECT_EQ(saved(without), before);
    EXPECT_TRUE(mine.renumber());
    EXPECT_EQ(saved(mine), before);
}

// Of a server without advancements there is nothing, whatever the numbers are.
TEST_F(PackAdvancement, NoneIsNoneOfAPacksEither) {
    const std::shared_ptr<const Set> set = of({file("x:mine", kNever)});
    ASSERT_TRUE(set);
    const Now now(set.get());
    server::Advancements none = server::Advancements::none();
    EXPECT_EQ(none.listens(), 0u);
    for (const u32 n : {0u, set->tables.count - 1, 65534u}) EXPECT_FALSE(none.done(n) || none.met(n) || none.begun(n)) << n;
    EXPECT_FALSE(none.renumber() || none.begun());
    EXPECT_EQ(none.award(set->tables.criteria - 1, 1), server::Advancements::Award::kNothing);
}
