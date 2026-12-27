// SPDX-License-Identifier: GPL-3.0-or-later
// What a client is told of a pack's entry is what vanilla's codec writes for it (server/packs/record.hpp: "As it is read it is
// written"), and no more than a client takes (server/packs/told.cpp).
//
// The jar's files are what vanilla's own codecs wrote (its data generator), as JSON: so each of them, read as a pack's, has to be
// told as it stands - every field of it, every value, and none beside them. That is the oracle of what is written; it is asked of
// every kind that clients are told of and whose files are read.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"
#include "server/packs/told.hpp"

using namespace pack_numbers;

namespace {

// Where two tags say something else, by their paths: a number is what it is to a codec, whatever kind of number a tag has it as.
void differ(nbt::Tag file, nbt::Tag told, const std::string& path, std::set<std::string>& out) {
    if (file.numeric() && told.numeric()) {
        if (static_cast<float>(file.as_double()) != static_cast<float>(told.as_double())) out.insert(path + ": another number");
        return;
    }
    if (file.type != told.type) return void(out.insert(path + ": of another type"));
    if (file.type == nbt::kString) {
        if (file.str() != told.str()) out.insert(path + ": " + std::string(file.str()) + ", told as " + std::string(told.str()));
    } else if (file.type == nbt::kList) {
        std::vector<nbt::Tag> a, b;
        for (const nbt::Tag e : file.elements()) a.push_back(e);
        for (const nbt::Tag e : told.elements()) b.push_back(e);
        if (a.size() != b.size()) return void(out.insert(path + ": a list of another length"));
        for (usize i = 0; i < a.size(); ++i) differ(a[i], b[i], path + "[]", out);
    } else if (file.type == nbt::kCompound) {
        for (const nbt::Tag e : file.entries())
            if (const nbt::Tag its = told.get(e.name()))
                differ(e, its, path + "." + std::string(e.name()), out);
            else
                out.insert(path + "." + std::string(e.name()) + ": not told");
        for (const nbt::Tag e : told.entries())
            if (!file.get(e.name())) out.insert(path + "." + std::string(e.name()) + ": told, and not in the file");
    }
}

constexpr std::string_view kKinds[] = {"chat_type",
                                       "trim_pattern",
                                       "trim_material",
                                       "wolf_variant",
                                       "wolf_sound_variant",
                                       "pig_variant",
                                       "pig_sound_variant",
                                       "frog_variant",
                                       "cat_variant",
                                       "cat_sound_variant",
                                       "cow_variant",
                                       "cow_sound_variant",
                                       "chicken_variant",
                                       "chicken_sound_variant",
                                       "zombie_nautilus_variant",
                                       "painting_variant",
                                       "sulfur_cube_archetype",
                                       "banner_pattern",
                                       "enchantment",
                                       "jukebox_song",
                                       "instrument",
                                       "decorated_pot_pattern",
                                       "dialog",
                                       "block_transformer",
                                       "test_environment",
                                       "test_instance",
                                       "damage_type",
                                       "worldgen/block_state_provider",
                                       "worldgen/biome",
                                       "world_clock",
                                       "dimension_type"};
// (Of timelines there is a test of their own below: a clock has a time marker once, so none can be there twice.)
// What of a biome's file is the server's own: what is no field of Biome.NETWORK_CODEC, and of its attributes those that are not
// syncable. (All that the jar's biomes have of them.)
constexpr std::string_view kOfABiome[] = {"carvers",
                                          "features",
                                          "attributes.minecraft:gameplay/natural_mob_spawns",
                                          "attributes.minecraft:gameplay/creature_world_gen_spawn_probability",
                                          "attributes.minecraft:gameplay/increased_fire_burnout",
                                          "attributes.minecraft:gameplay/snow_golem_melts",
                                          "attributes.minecraft:gameplay/can_pillager_patrol_spawn"};

// ...and of a dimension's type.
constexpr std::string_view kOfAType[] = {
    "bed_rule", "straw_bed_rule", "respawn_anchor_works", "nether_portal_spawns_piglin", "can_start_raid", "snow_golem_melts"};

struct PackSaid : PackNumbers {
    std::unique_ptr<Run> registries;
    std::vector<std::string> wrong;
    proto::ToldEntries told;

    void read(const Strings& on) {
        wrong.clear(), told.clear(), registries.reset();
        registries = run(on);
        const Resources files = laid(on);
        const Numbers numbers;
        const Compilation lines;
        Problems problems(files);
        Told hears;
        Once made;
        read_kinds(Reading{files, numbers, problems, lines, nullptr, nullptr, false, &hears}, made);
        for (const Problems::Wrong& w : problems.all()) wrong.push_back(w.id + ": " + w.what);
        if (wrong.empty()) {
            EXPECT_TRUE(hears.all(told, err)) << err;
        }
    }
    std::string of(std::string_view folder, u32 behind_the_jars = 0) const {
        const reg::Registry& r = *reg::registry_named(folder);
        const auto& all = told.at(static_cast<usize>(&r - reg::registries));
        const auto at = std::ranges::find(all, r.jar + behind_the_jars, &proto::ToldEntry::number);
        std::string out;
        if (at == all.end()) return out;
        nbt::Doc doc;
        EXPECT_EQ(doc.parse(at->what, nbt::Form::kNameless, nbt::kUntrusted), nbt::Error::kNone);
        nbt::print_snbt(doc.root(), out);
        return out;
    }
};

}  // namespace

TEST(PackSaidOracle, OfTheJarsFilesItIsWhatStandsInThem) {
    for (const std::string_view folder : kKinds) {
        oracle::Twice twice({folder});
        Reading r = twice.reading();
        Told hears;
        r.told = &hears;
        Once made;
        read_kinds(r, made);
        proto::ToldEntries told;
        std::string err;
        ASSERT_TRUE(hears.all(told, err)) << folder << ": " << err;
        const reg::Registry& of = *reg::registry_named(folder);
        const auto& entries = told.at(static_cast<usize>(&of - reg::registries));
        EXPECT_EQ(entries.size(), of.jar) << folder;
        std::set<std::string> out;
        const Resources& files = twice.reading().files;
        for (const proto::ToldEntry& e : entries) {
            const std::string name(of.names[e.number]);
            const auto stack = files.stack("x", std::string(folder) + "/" + name.substr(2) + ".json");
            ASSERT_FALSE(stack.empty()) << name;
            Reading::Buffers b;
            std::string why;
            ASSERT_TRUE(r.read(stack.back(), b, why)) << why;
            nbt::Doc doc;
            ASSERT_EQ(doc.parse(e.what, nbt::Form::kNameless, nbt::kUntrusted), nbt::Error::kNone);
            differ(b.doc.root(), doc.root(), std::string(folder), out);
        }
        // What is the server's own (kServersOwn), and nothing else.
        const std::string own = folder.ends_with("_variant") && !folder.ends_with("sound_variant") && folder != "painting_variant"
                                    ? std::string(folder) + ".spawn_conditions: not told"
                                    : "";
        out.erase(own);
        if (folder == "worldgen/biome") {
            for (const std::string_view field : kOfABiome)
                EXPECT_EQ(out.erase(std::string(folder) + "." + std::string(field) + ": not told"), 1u) << field;
        }
        if (folder == "dimension_type") {
            for (const std::string_view field : kOfAType)
                EXPECT_EQ(out.erase("dimension_type.attributes.minecraft:gameplay/" + std::string(field) + ": not told"), 1u)
                    << field;
        }
        EXPECT_TRUE(out.empty()) << testing::PrintToString(out);
    }
}

// The jar's timelines, each put in its own place by a pack: told as they stand, but for the tracks that are the server's.
TEST_F(PackSaid, ATimelineWithoutTheServersTracks) {
    const std::set<std::string> kServers = {"bees_stay_in_hive",
                                            "cat_waking_up_gift_chance",
                                            "eyeblossom_open",
                                            "monsters_burn",
                                            "turtle_egg_hatch_chance",
                                            "can_pillager_patrol_spawn",
                                            "surface_slime_spawn_chance",
                                            "villager_activity",
                                            "baby_villager_activity"};
    const Resources jar(laid({}));
    Strings files;
    std::map<std::string, std::string> of_the_jar;
    jar.each("timeline", ".json", [&](const std::string& id, std::span<const Resources::Resource> stack) {
        of_the_jar[id] = std::string(jar.own_text(stack.back()));
        files.push_back("minecraft/timeline/" + id.substr(10) + ".json=" + of_the_jar[id]);
    });
    ASSERT_EQ(files.size(), reg::timeline::kCount);
    put("a", files);
    read({"a"});
    ASSERT_EQ(wrong, Strings{});
    std::set<std::string> out;
    const auto& entries = told.at(reg::timeline::kRegistry);
    ASSERT_EQ(entries.size(), files.size());
    for (const proto::ToldEntry& e : entries) {
        Json json;
        base::ByteBuf tag;
        nbt::Doc stands, its;
        std::string why;
        ASSERT_TRUE(json.parse(of_the_jar[std::string(reg::timeline::kNames[e.number])], why)) << why;
        ASSERT_TRUE(to_tag(json.root(), tag, why)) << why;
        ASSERT_EQ(stands.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kUntrusted), nbt::Error::kNone);
        ASSERT_EQ(its.parse(e.what, nbt::Form::kNameless, nbt::kUntrusted), nbt::Error::kNone);
        differ(stands.root(), its.root(), "", out);
    }
    for (const std::string& name : kServers) out.erase(".tracks.minecraft:gameplay/" + name + ": not told");
    out.erase(".tracks: not told");  // (one that has no others)
    EXPECT_TRUE(out.empty()) << testing::PrintToString(out);
}

// How dark a monster wants it is told by what the provider comes to: ClampedInt's codec has minInclusive() and maxInclusive() for
// its getters, which are not the numbers it was given. And a constant is its number.
TEST_F(PackSaid, ALightByWhatItComesTo) {
    const auto type = [](const std::string& light) {
        return "x/dimension_type/a.json={\"has_skylight\":true,\"has_ceiling\":false,\"has_ender_dragon_fight\":false,"
               "\"coordinate_scale\":1,\"min_y\":0,\"height\":256,\"logical_height\":256,\"infiniburn\":\"#infiniburn_"
               "overworld\","
               "\"ambient_light\":0,\"monster_spawn_block_light_limit\":0,\"monster_spawn_light_level\":" +
               light + "}";
    };
    const auto told_as = [&](const std::string& light) {
        put("a", {type(light)});
        read({"a"});
        if (!wrong.empty()) return wrong[0];
        const auto& all = told.at(reg::dimension_type::kRegistry);
        nbt::Doc doc;
        EXPECT_EQ(doc.parse(all.back().what, nbt::Form::kNameless, nbt::kUntrusted), nbt::Error::kNone);
        std::string out;
        nbt::print_snbt(doc.root().get("monster_spawn_light_level"), out);
        return out;
    };
    const auto has = [](const std::string& in, std::initializer_list<std::string_view> all) {
        for (const std::string_view one : all) EXPECT_NE(in.find(one), std::string::npos) << in << ": " << one;
    };
    EXPECT_EQ(told_as("7"), "7");
    EXPECT_EQ(told_as("{\"type\":\"constant\",\"value\":7}"), "7");
    has(told_as("{\"type\":\"clamped\",\"source\":4,\"min_inclusive\":1,\"max_inclusive\":9}"),
        {"min_inclusive:4", "max_inclusive:4", "source:4", "\"minecraft:clamped\""});
    has(told_as("{\"type\":\"clamped\",\"source\":{\"type\":\"uniform\",\"min_inclusive\":-5,\"max_inclusive\":40},"
                "\"min_inclusive\":1,\"max_inclusive\":9}"),
        {"min_inclusive:1", "max_inclusive:9", "min_inclusive:-5", "max_inclusive:40", "\"minecraft:uniform\""});
    has(told_as("{\"type\":\"weighted_list\",\"distribution\":[{\"data\":3,\"weight\":2},{\"data\":5,\"weight\":7}]}"),
        {"data:3", "weight:2", "data:5", "weight:7", "\"minecraft:weighted_list\""});
    EXPECT_EQ(told_as("{\"type\":\"weighted_list\",\"distribution\":[{\"data\":3,\"weight\":1},{\"data\":20,\"weight\":1}]}"),
              "x:a: Value provider too high: 15 [3-20]");
    EXPECT_EQ(told_as("-1"), "x:a: Value provider too low: 0 [-1--1]");
}

// As somebody types it, and as it is written: names in full, texts as vanilla writes them, a list of one as that one, a constant
// as its number, and neither what no codec knows nor what is as if it were not there.
TEST_F(PackSaid, NothingThatSomebodySpelled) {
    put("a", {"x/painting_variant/a.json={\"width\":3.9,\"height\":4294967297,\"asset_id\":\"wide\",\"title\":[{\"text\":\"a\"}],"
              "\"author\":{\"text\":\"b\",\"bold\":true,\"what\":1},\"comment\":\"mine\"}",
              "x/sulfur_cube_archetype/a.json={\"items\":[\"stick\"],\"attribute_modifiers\":[],\"buoyant\":false,"
              "\"contact_damage\":{\"damage_type\":\"cactus\",\"attribute_to_source\":true,\"amount\":{\"type\":\"constant\","
              "\"value\":2}},"
              "\"knockback_modifiers\":{\"horizontal_power\":1,\"vertical_power\":0.5,\"x\":1},"
              "\"sound_settings\":{\"hit_sound\":{\"sound_id\":\"a\",\"range\":\"far\"},\"push_sound\":\"block.anvil.use\","
              "\"push_sound_impulse_threshold\":1,\"push_sound_cooldown\":1}}",
              "x/instrument/"
              "a.json={\"sound_event\":{\"sound_id\":\"x:a\",\"range\":2},\"use_duration\":1,\"range\":2,\"durability_damage\":0,"
              "\"description\":\"\"}",
              "x/trim_pattern/a.json={\"asset_id\":\"a\",\"description\":\"\"}",
              "x/dialog/a.json={\"type\":\"notice\",\"title\":{\"text\":\"a\"},\"pause\":true,\"x\":[1,2]}",
              "x/chat_type/a.json={\"chat\":{\"translation_key\":\"a\",\"parameters\":[\"sender\"],\"style\":{}},"
              "\"narration\":{\"translation_key\":\"a\",\"parameters\":[],\"style\":{\"bold\":false,\"x\":1}}}"});
    read({"a"});
    EXPECT_EQ(wrong, Strings{});
    EXPECT_EQ(of("painting_variant"), "{asset_id:\"minecraft:wide\",author:{bold:1b,text:\"b\"},height:1,title:\"a\",width:3}");
    EXPECT_EQ(of("sulfur_cube_archetype"),
              "{attribute_modifiers:[],contact_damage:{amount:2.0f,attribute_to_source:1b,damage_type:\"minecraft:cactus\"},"
              "items:\"minecraft:stick\",knockback_modifiers:{horizontal_power:1.0f,vertical_power:0.5f},"
              "sound_settings:{hit_sound:{sound_id:\"minecraft:a\"},push_sound:\"minecraft:block.anvil.use\","
              "push_sound_cooldown:1.0f,push_sound_impulse_threshold:1.0f}}");
    EXPECT_EQ(of("instrument"), "{description:\"\",range:2.0f,sound_event:{range:2.0f,sound_id:\"x:a\"},use_duration:1.0f}");
    EXPECT_EQ(of("trim_pattern"), "{asset_id:\"minecraft:a\",decal:0b,description:\"\"}");
    EXPECT_EQ(of("dialog"), "{title:\"a\",type:\"minecraft:notice\"}");
    EXPECT_EQ(of("chat_type"),
              "{chat:{parameters:[\"sender\"],translation_key:\"a\"},"
              "narration:{parameters:[],style:{bold:0b},translation_key:\"a\"}}");
}

// A client reads two million bytes of one entry, as NbtAccounter counts them, and is thrown out by one more. As it is typed this
// text is over that, and as it is written it is a quarter of it: it is told. Three times as long it is a mistake in its file.
TEST_F(PackSaid, NoMoreThanAClientTakes) {
    const auto text = [](int n) {
        std::string out = "{\"text\":\"\",\"extra\":[";
        for (int i = 0; i < n; ++i) out += i ? ",{\"text\":\"x\"}" : "{\"text\":\"x\"}";
        return out + "]}";
    };
    const auto pack = [&](int n) {
        return Strings{"x/dialog/a.json={\"type\":\"notice\",\"title\":" + text(n) + "}",
                       "x/trim_pattern/a.json={\"asset_id\":\"a\",\"description\":" + text(n) + "}"};
    };
    put("a", pack(12'940));
    read({"a"});
    EXPECT_EQ(wrong, Strings{});
    put("a", pack(60'000));
    read({"a"});
    ASSERT_EQ(wrong.size(), 2u);
    for (const std::string& w : wrong) EXPECT_NE(w.find("more than a client can be told"), std::string::npos) << w;
}

// A whole number that no 64 bits hold: the server takes its low ones out of JSON, and that is what it tells. In what is told as
// it stands a client would make something else of it, and so it is a mistake.
TEST_F(PackSaid, NumbersAreAsAClientReadsThem) {
    put("a", {"x/jukebox_song/a.json={\"sound_event\":\"music_disc.13\",\"description\":\"\",\"length_in_seconds\":1,"
              "\"comparator_output\":42949672960000000000}"});
    read({"a"});
    EXPECT_EQ(wrong, Strings{});
    EXPECT_NE(of("jukebox_song").find("comparator_output:0"), std::string::npos) << of("jukebox_song");
    put("a", {"x/test_environment/"
              "a.json={\"type\":\"all_of\",\"definitions\":[{\"type\":\"clock_time\",\"clock\":\"overworld\",\"time\":"
              "42949672960000000000}]}"});
    read({"a"});
    ASSERT_EQ(wrong.size(), 1u);
    EXPECT_NE(wrong[0].find("too large"), std::string::npos) << wrong[0];
}
