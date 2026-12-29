// SPDX-License-Identifier: GPL-3.0-or-later
// What a client is told of the registries as it is configured (server/packs/told.hpp, proto/static_data.hpp), and the three
// readers it was built with: pictures, wolves, enchantments.
#include <algorithm>
#include <map>
#include <numeric>

#include "item/components.hpp"
#include "item/stations.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/frame.hpp"
#include "proto/live.hpp"
#include "proto/static_data.hpp"
#include "proto/tags.hpp"
#include "server/items/loot.hpp"
#include "server/packs/config_burst.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/library.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/told.hpp"

#include PROTO_GEN_BLOBS_HPP
#include PROTO_GEN_COMBAT_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_RECIPES_HPP

using namespace pack_numbers;
namespace gen = proto::gen;

namespace {

// A registry as a client hears of it: its entries in their order, each with what it is, as SNBT - "" where only its name is said.
using Heard = std::vector<std::pair<std::string, std::string>>;

struct Burst {
    std::map<std::string, Heard> registries;
    std::vector<u8> tags;  // update_tags, whole
};

// The frames of a burst that is not deflated: a length, and a packet of it.
Burst heard(const base::ByteBuf& burst) {
    Burst out;
    proto::Reader all(burst.data, burst.len);
    while (all.ok && all.remaining()) {
        const u32 n = all.varint();
        const std::span<const u8> body = all.bytes(n);
        proto::Reader r(body);
        const u32 id = r.varint();
        if (id != proto::ids::configuration::cb::kRegistryData) {
            EXPECT_EQ(id, proto::ids::configuration::cb::kUpdateTags);
            out.tags.assign(body.begin(), body.end());
            continue;
        }
        Heard& its = out.registries[std::string(r.str(~0u))];
        for (u32 left = r.varint(); left--;) {
            auto& [name, what] = its.emplace_back(std::string(r.str(~0u)), std::string());
            if (!r.u8v()) continue;
            nbt::Doc doc;
            EXPECT_EQ(doc.parse({r.p, r.remaining()}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone) << name;
            nbt::print_snbt(doc.root(), what);
            r.bytes(doc.size());
        }
        EXPECT_TRUE(r.done());
    }
    EXPECT_TRUE(all.ok);
    return out;
}

struct PackTold : PackNumbers {
    std::unique_ptr<Run> registries;
    Once made;
    base::LiveTables tables;
    std::vector<std::string> wrong;
    base::ByteBuf burst;

    // What the server makes of these packs, as read_once does it but for `left_out`: which files somebody has found wrong.
    Burst told(const Strings& on, const std::vector<std::pair<std::string, std::string>>& left_out = {}) {
        tables.undo(), registries.reset(), made.rows = {}, wrong.clear();
        Resources files = laid(on);
        for (const auto& [space, path] : left_out) EXPECT_TRUE(files.leave_out(space, path)) << path;
        registries = std::make_unique<Run>();
        EXPECT_TRUE(make_numbers(&files, kept, &takes_entries, registries->rows, err)) << err;
        registries->tables.apply(registries->rows.patches());
        const Numbers numbers;
        const Compilation lines;
        Problems problems(files);
        Told hears;
        read_kinds(Reading{files, numbers, problems, lines, nullptr, nullptr, false, &hears}, made);
        for (const Problems::Wrong& w : problems.all()) wrong.push_back(w.id + ": " + w.what);
        if (!wrong.empty()) return {};  // (it is read again without them, ahead of anybody's being told)
        EXPECT_TRUE(hears.all(made.told, err)) << err;
        tables.apply(made.rows.patches());
        burst.clear();
        EXPECT_TRUE(proto::build_config_burst(burst, -1, made.told, nullptr, err)) << err;
        return heard(burst);
    }
};

const std::string kHaste =
    "{\"description\":{\"text\":\"Haste\",\"color\":\"red\"},\"supported_items\":[\"iron_pickaxe\",\"stone_pickaxe\"],"
    "\"primary_items\":\"iron_pickaxe\",\"exclusive_set\":[\"x:other\",\"sharpness\"],\"weight\":1000,\"max_level\":7,"
    "\"min_cost\":{\"base\":100000,\"per_level_above_first\":-3},\"max_cost\":{\"base\":200000,\"per_level_above_first\":4},"
    "\"anvil_cost\":300,\"slots\":[\"mainhand\",\"feet\"],\"effects\":{\"minecraft:prevent_equipment_drop\":{}}}";
const std::string kOther =
    "{\"description\":\"Other\",\"supported_items\":\"#swords\",\"weight\":1,\"max_level\":1,\"min_cost\":{\"base\":1,"
    "\"per_level_above_first\":0},\"max_cost\":{\"base\":1,\"per_level_above_first\":0},\"anvil_cost\":0,\"slots\":[]}";
std::string wolf(const std::string& conditions) {
    const std::string looks = "{\"wild\":\"x:a\",\"tame\":\"x:b\",\"angry\":\"x:c\"}";
    return "{\"assets\":" + looks + ",\"baby_assets\":" + looks + ",\"spawn_conditions\":" + conditions + "}";
}

}  // namespace

// Without a pack the burst is what it always was, to the byte: the jar's packets, one behind the other.
TEST(ConfigBurst, WithoutAPackIsTheJarsToTheByte) {
    for (const i32 threshold : {-1, 256}) {
        base::ByteBuf own, made;
        proto::Reader r(gen::kRegistryDataBlob, sizeof gen::kRegistryDataBlob);
        for (u32 left = r.varint(); left--;) {
            const u32 n = r.varint();
            ASSERT_TRUE(proto::frame_raw(own, threshold, r.bytes(n)));
        }
        ASSERT_TRUE(proto::frame_raw(own, threshold, {gen::kTagsBlob, sizeof gen::kTagsBlob}));
        std::string err;
        ASSERT_TRUE(proto::build_config_burst(made, threshold, {}, nullptr, err)) << err;
        ASSERT_EQ(own.len, made.len);
        EXPECT_EQ(std::memcmp(own.data, made.data, own.len), 0);
    }
}

// Of what a pack brings a client is told what it is, by the number the server gives it; of all else the name alone, which it
// knows.
TEST_F(PackTold, AClientIsToldWhatIsNew) {
    put("a", {"x/painting_variant/wide.json={\"width\":16,\"height\":2,\"asset_id\":\"x:wide\",\"title\":\"Wide\"}",
              "minecraft/painting_variant/bomb.json={\"width\":3,\"height\":3,\"asset_id\":\"bomb\"}",
              "x/enchantment/haste.json=" + kHaste, "x/enchantment/other.json=" + kOther,
              "x/wolf_variant/blue.json=" + wolf("[{\"priority\":1}]")});
    const Burst b = told({"a"});
    EXPECT_EQ(wrong, Strings{});
    EXPECT_EQ(b.registries.size(), 34u);  // (RegistryDataLoader.SYNCHRONIZED_REGISTRIES)
    const Heard& pictures = b.registries.at("minecraft:painting_variant");
    ASSERT_EQ(pictures.size(), reg::painting_variant::kCount + 1);
    for (u32 i = 0; i < pictures.size(); ++i) {
        EXPECT_EQ(pictures[i].first, reg::painting_variant::names()[i]);
        if (i == reg::painting_variant::kBomb)
            EXPECT_EQ(pictures[i].second, "{asset_id:\"minecraft:bomb\",height:3,width:3}");
        else if (i == reg::painting_variant::kCount)
            EXPECT_EQ(pictures[i].second, "{asset_id:\"x:wide\",height:2,title:\"Wide\",width:16}");
        else
            EXPECT_EQ(pictures[i].second, "");
    }
    // Less what is the server's own: when a wolf comes. (What an enchantment does is the client's too: it asks how far a riptide
    // throws its player, how fast a crossbow is drawn.)
    EXPECT_EQ(b.registries.at("minecraft:wolf_variant").back().second,
              "{assets:{angry:\"x:c\",tame:\"x:b\",wild:\"x:a\"},baby_assets:{angry:\"x:c\",tame:\"x:b\",wild:\"x:a\"}}");
    const Heard& enchantments = b.registries.at("minecraft:enchantment");
    ASSERT_EQ(enchantments.size(), reg::enchantment::kCount + 2);
    EXPECT_EQ(enchantments[reg::enchantment::kCount].first, "x:haste");
    EXPECT_NE(enchantments[reg::enchantment::kCount].second.find("description:{color:\"red\",text:\"Haste\"}"),
              std::string::npos);
    EXPECT_NE(enchantments[reg::enchantment::kCount].second.find("effects:{\"minecraft:prevent_equipment_drop\":{}}"),
              std::string::npos)
        << enchantments[reg::enchantment::kCount].second;
    EXPECT_EQ(b.tags, std::vector<u8>(std::begin(gen::kTagsBlob), std::end(gen::kTagsBlob)));
}

// A pack that says something else of one of the jar's takes nothing from it that it says as well: a client would find a riptide
// that throws nobody.
TEST_F(PackTold, WhatOneOfTheJarsDoesIsToldWithIt) {
    put("a", {"minecraft/enchantment/riptide.json={\"description\":\"Riptide\",\"supported_items\":\"trident\",\"weight\":1,"
              "\"max_level\":3,\"min_cost\":{\"base\":17,\"per_level_above_first\":7},\"max_cost\":{\"base\":50,"
              "\"per_level_above_first\":0},\"anvil_cost\":4,\"slots\":[\"hand\"],\"effects\":{"
              "\"minecraft:trident_spin_attack_strength\":{\"type\":\"minecraft:add\",\"value\":1.5}}}"});
    const Burst b = told({"a"});
    EXPECT_EQ(wrong, Strings{});
    const auto& [name, what] = b.registries.at("minecraft:enchantment").at(reg::enchantment::kRiptide);
    EXPECT_EQ(name, "minecraft:riptide");
    EXPECT_NE(what.find("\"minecraft:trident_spin_attack_strength\":{type:"), std::string::npos) << what;
    EXPECT_EQ(gen::loot::kEnchantments[reg::enchantment::kRiptide].weight, 1);
}

// The rows that come of it.
TEST_F(PackTold, AndTheServerHasTheRows) {
    put("a", {"x/painting_variant/wide.json={\"width\":16,\"height\":2,\"asset_id\":\"x:wide\"}",
              "x/enchantment/haste.json=" + kHaste, "x/enchantment/other.json=" + kOther});
    told({"a"});
    namespace loot = server::loot;
    namespace it = gen::item;
    const gen::painting::Variant& wide = gen::painting::kVariants[reg::painting_variant::kCount];
    EXPECT_EQ(wide.width, 16);
    EXPECT_EQ(wide.height, 2);
    EXPECT_FALSE(wide.placeable);  // (which a tag says, and that is the jar's)
    EXPECT_TRUE(gen::painting::kVariants[reg::painting_variant::kKebab].placeable);
    constexpr u32 kHere = reg::enchantment::kCount, kThere = kHere + 1;
    EXPECT_TRUE(loot::enchantment_supports(kHere, it::kIronPickaxe) && loot::enchantment_supports(kHere, it::kStonePickaxe));
    EXPECT_FALSE(loot::enchantment_supports(kHere, it::kDiamondSword) || loot::enchantment_supports(kThere, it::kIronPickaxe));
    EXPECT_TRUE(loot::enchantment_supports(kThere, it::kDiamondSword));
    EXPECT_EQ(loot::enchantment_max_level(kHere), 7u);
    EXPECT_EQ(loot::enchantment_anvil_cost(kHere), 300u);
    EXPECT_FALSE(loot::enchantments_compatible(kHere, kThere) || loot::enchantments_compatible(kThere, kHere));
    EXPECT_FALSE(loot::enchantments_compatible(kHere, reg::enchantment::kSharpness));
    EXPECT_TRUE(loot::enchantments_compatible(kThere, reg::enchantment::kSharpness));
    const gen::loot::Enchantment& row = gen::loot::kEnchantments[kHere];
    EXPECT_EQ(row.weight, 1000);
    EXPECT_EQ(row.min_base + row.min_per, 99'997);
    EXPECT_EQ(row.max_base + row.max_per, 200'004);
    EXPECT_EQ(gen::combat::kSlots[kHere], 0b101);
    EXPECT_EQ(gen::recipe::kEnchantmentMinCost[kHere][1], -3);
    for (const gen::ByEntry& t : gen::tables_by_entry()) EXPECT_GE(*t.rows, t.needs()) << t.table;
}

// Codec.INT takes any number for a cost, and Java counts with it as it does: what an int does not hold comes round.
TEST_F(PackTold, CostsAreCountedAsJavaDoes) {
    put("a", {"x/enchantment/dear.json={\"description\":\"Dear\",\"supported_items\":\"#swords\",\"weight\":1,\"max_level\":4,"
              "\"min_cost\":{\"base\":1,\"per_level_above_first\":1000000000},\"max_cost\":{\"base\":100,"
              "\"per_level_above_first\":0},\"anvil_cost\":0,\"slots\":[]}"});
    told({"a"});
    EXPECT_EQ(wrong, Strings{});
    namespace loot = server::loot;
    constexpr u16 kDear = static_cast<u16>(reg::enchantment::kCount);
    const loot::Draws draws{nullptr, [](void*, i32) { return 0; }, [](void*) { return 0.5f; }};
    loot::Chosen chosen[loot::kMostChosen];
    // Three thousand million and one, for its fourth level, is less than nought: that is what thirty levels buy.
    ASSERT_EQ(loot::select_enchantments(draws, gen::item::kDiamondSword, 1, 29, std::span<const u16>(&kDear, 1), chosen), 1u);
    EXPECT_EQ(chosen[0].enchantment, kDear);
    EXPECT_EQ(chosen[0].level, 4);
    item::ItemStack sword(gen::item::kDiamondSword, 1);
    loot::enchant_stack(sword, kDear, 4);
    EXPECT_EQ(item::grind_experience(sword), -1'294'967'295);
    loot::enchant_stack(sword, reg::enchantment::kSharpness, 1);
    EXPECT_EQ(item::grind_experience(sword), -1'294'967'294);
    loot::set_enchantment(sword, kDear, 2, false);
    EXPECT_EQ(item::grind_experience(sword), 1'000'000'002);
}

// One whose file is wrong has its number, and may be on what a client is shown: it is told of it as of one of the jar's, by its
// own name, and without what that one does.
TEST_F(PackTold, AClientIsToldOfWhatIsWrong) {
    put("a", {"x/painting_variant/none.json={\"width\":17,\"height\":2,\"asset_id\":\"x:wide\"}", "x/enchantment/none.json={}",
              "x/enchantment/other.json=" + kOther,
              "x/wolf_variant/none.json=" + wolf("[{\"priority\":1,\"condition\":{\"type\":\"x:no\"}}]")});
    told({"a"});
    EXPECT_EQ(wrong.size(), 3u);
    base::ByteBuf none;
    EXPECT_FALSE(proto::build_config_burst(none, -1, made.told, nullptr, err));
    const Burst b =
        told({"a"}, {{"x", "painting_variant/none.json"}, {"x", "enchantment/none.json"}, {"x", "wolf_variant/none.json"}});
    const auto& [picture, what] = b.registries.at("minecraft:painting_variant").back();
    EXPECT_EQ(picture, "x:none");
    EXPECT_NE(what.find("title:\"x:none\""), std::string::npos) << what;
    EXPECT_NE(what.find("width:"), std::string::npos) << what;
    const Heard& enchantments = b.registries.at("minecraft:enchantment");
    ASSERT_EQ(enchantments.size(), reg::enchantment::kCount + 2);
    const std::string& nothing = enchantments[reg::enchantment::kCount].second;
    EXPECT_NE(nothing.find("description:\"x:none\""), std::string::npos) << nothing;
    EXPECT_EQ(nothing.find("effects"), std::string::npos) << nothing;
    EXPECT_NE(b.registries.at("minecraft:wolf_variant").back().second.find("baby_assets"), std::string::npos);
    EXPECT_EQ(gen::painting::kVariants[reg::painting_variant::kCount].width, 1);
    EXPECT_FALSE(server::loot::enchantment_supports(reg::enchantment::kCount, gen::item::kDiamondSword));
}

// An entry that nobody has said a word of is not told by its name alone: the client would look for it in its own copy of the
// game.
TEST_F(PackTold, NothingIsToldByHalf) {
    put("a", {"x/painting_variant/wide.json={\"width\":16,\"height\":2,\"asset_id\":\"x:wide\"}"});
    told({"a"});
    base::ByteBuf out;
    EXPECT_FALSE(proto::build_config_burst(out, -1, {}, nullptr, err));
    EXPECT_NE(err.find("painting_variant"), std::string::npos) << err;
}

// A reload that has changed a tag has other bytes for whoever logs in from then on: the registries as they are in this run, and
// the tags as they are now.
TEST_F(PackTold, WhoeverComesBehindAReloadIsToldItsTags) {
    put("a", {"x/painting_variant/wide.json={\"width\":16,\"height\":2,\"asset_id\":\"x:wide\"}"});
    told({"a"});
    ConfigBurst login;
    EXPECT_FALSE(login.look());
    login.open(made.told, 256, {});
    Library library;
    const std::shared_ptr<const ConfigBurst::Told> first = login.made(library, err);
    ASSERT_TRUE(first) << err;
    EXPECT_FALSE(login.look());  // (nobody is told of what is only made)
    login.set(first);
    EXPECT_EQ(login.look(), first);
    EXPECT_EQ(first->tags, library.parts.tags);
    library.parts.tags = 7;
    library.tags = std::make_shared<const proto::Tags>(
        std::vector<proto::Tags::Registry>{{"minecraft:item", {{"x:mine", {5, 3}}, {"x:none", {}}}}});
    login.open(made.told, -1, {});
    const std::shared_ptr<const ConfigBurst::Told> second = login.made(library, err), plain = login.made(Library(), err);
    ASSERT_TRUE(second && plain) << err;
    EXPECT_EQ(second->tags, 7u);
    const Burst was = heard(plain->frames), is = heard(second->frames);
    EXPECT_EQ(was.registries, is.registries);
    std::vector<u8> tags{gen::kTagsBlob[0], 1, 14};  // (the packet's number, one registry)
    const auto text = [&](std::string_view s) { tags.insert(tags.end(), s.begin(), s.end()); };
    text("minecraft:item"), tags.insert(tags.end(), {2, 6}), text("x:mine"), tags.insert(tags.end(), {2, 5, 3, 6});
    text("x:none"), tags.push_back(0);
    EXPECT_EQ(is.tags, tags);
}

// ---------------------------------------------------------------------------- the oracle of pictures and enchantments

TEST(PackPaintings, OfTheJarsFilesAreTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_paintings(jar.reading(), made);
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(gen::painting::kVariants), gen::painting::jar::kVariants,
                                  reg::painting_variant::kNames));
}
TEST(PackPaintings, OfTheSameFilesInAPackAreTheSameButForWhatATagSays) {
    oracle::Twice twice({"painting_variant"});
    Once made;
    read_paintings(twice.reading(), made);
    std::vector<gen::painting::Variant> own(std::begin(gen::painting::jar::kVariants), std::end(gen::painting::jar::kVariants));
    for (gen::painting::Variant& v : own) v.placeable = false;
    EXPECT_TRUE(
        oracle::same_rows(oracle::of_the_pack(made.rows.made_for(gen::painting::kVariants)), own, reg::painting_variant::kNames));
}

TEST(PackEnchantments, OfTheJarsFilesAreTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_enchantments(jar.reading(), made);
    EXPECT_TRUE(
        oracle::same_rows(made.rows.made_for(gen::loot::kEnchantments), gen::loot::jar::kEnchantments, reg::enchantment::kNames));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(gen::combat::kSlots), gen::combat::jar::kSlots, reg::enchantment::kNames));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(gen::recipe::kEnchantmentMinCost), gen::recipe::jar::kEnchantmentMinCost,
                                  reg::enchantment::kNames));
}
TEST(PackEnchantments, OfTheSameFilesInAPackAreTheSameRows) {
    oracle::Twice twice({"enchantment"});
    Once made;
    read_enchantments(twice.reading(), made);
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(gen::loot::kEnchantments)),
                                  gen::loot::jar::kEnchantments, reg::enchantment::kNames));
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(gen::combat::kSlots)), gen::combat::jar::kSlots,
                                  reg::enchantment::kNames));
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(gen::recipe::kEnchantmentMinCost)),
                                  gen::recipe::jar::kEnchantmentMinCost, reg::enchantment::kNames));
}

// What no client would take is said, and is nobody's: a pack of a few hundred kilobytes whose tags name one another makes a
// packet of more than a frame may hold - as the server starts, and at a reload, which then has failed (Keeper::read: "What there
// was is kept").
TEST(ConfigBurst, TagsThatAreMoreThanAPacketHoldsAreRefused) {
    const proto::Tags& jars = proto::Tags::of_the_jar();
    const std::vector<proto::Tags::Registry> all = jars.all();
    std::vector<u32> every(gen::item::kCount);
    std::iota(every.begin(), every.end(), 0u);
    const auto with = [&](u32 n) {
        std::vector<proto::Tags::Registry> some = all;
        auto& of = std::ranges::find(some, std::string_view("minecraft:item"), &proto::Tags::Registry::key)->tags;
        for (u32 i = 0; i < n; ++i) of.push_back({"x:" + std::to_string(i), every});
        return proto::Tags(std::move(some));
    };
    for (const i32 threshold : {-1, 256}) {
        base::ByteBuf out;
        std::string err;
        const proto::Tags few = with(4), many = with(8192);
        EXPECT_TRUE(proto::build_config_burst(out, threshold, {}, &few, err)) << err;
        out.clear();
        EXPECT_FALSE(proto::build_config_burst(out, threshold, {}, &many, err));
        EXPECT_FALSE(err.empty());
    }
}
