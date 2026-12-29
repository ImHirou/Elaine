// SPDX-License-Identifier: GPL-3.0-or-later
// What a block makes of the sulfur cube that has swallowed it (server/packs/read/archetypes.cpp).
//
// What no file of the jar's says, each with a pack below: items as a list, or one by its name; an item of two archetypes; one
// that is swallowed and of none, and one of an archetype that is not swallowed; a contact damage that is drawn, or has the cube
// behind it; an explosion that burns; a sound that is written out, and none; no attributes at all; what a cube does where it
// goes, but for the jar's one disk of ice.
#include <map>

#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/sounds.hpp"
#include "server/packs/enchantment_effects.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/sounds.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace pack_numbers;
namespace cube = proto::gen::mobs::sulfur_cube;
namespace it = proto::gen::item;
namespace snd = proto::gen::sound;

namespace {

const cube::Swallowed* of(std::span<const cube::Swallowed> items, u32 item) {
    const auto at = std::ranges::find(items, item, &cube::Swallowed::item);
    return at == items.end() ? nullptr : &*at;
}
// A row with what its places in the lists lead to in their stead: what two rows of different lists are compared by.
struct Whole {
    cube::Archetype row;
    std::vector<std::tuple<std::string, double, u32, u32>> given;
    std::vector<std::tuple<u32, bool, u32, float>> touches;
    u32 places;
};
Whole whole(const cube::Archetype& row, const cube::Given* given, const cube::Touch* touches) {
    Whole out{row, {}, {}, row.place_count};
    out.row.given = out.row.touch = out.row.place = 0;
    for (const cube::Given& g : std::span(given + row.given, row.given_count))
        out.given.emplace_back(g.id, g.amount, g.operation, g.attribute);
    for (const cube::Touch& t : std::span(touches + row.touch, row.touch_count))
        out.touches.emplace_back(t.type, t.by_the_cube, t.kind, t.amount[0]);
    return out;
}
// (A name is compared as a name: the rows have it by its address.)
void same_given(std::span<const cube::Given> made, std::span<const cube::Given> jar) {
    ASSERT_EQ(made.size(), jar.size());
    for (usize i = 0; i < made.size(); ++i)
        EXPECT_TRUE(std::string_view(made[i].id) == jar[i].id && made[i].amount == jar[i].amount &&
                    made[i].operation == jar[i].operation && made[i].attribute == jar[i].attribute)
            << i << ": " << made[i].id << ", and " << jar[i].id << " in the program";
}

struct PackCubes : PackNumbers {
    std::unique_ptr<Run> registries;
    Once made;
    base::LiveTables tables;
    std::vector<std::string> wrong;

    void read(const Strings& on) {
        tables.undo(), registries.reset(), made.rows = {}, made.sounds.reset(), wrong.clear();
        registries.reset(), registries = run(on);  // (the last are taken back first, or they stay for the next test)
        const Resources files = laid(on);
        const Numbers numbers;
        Problems problems(files);
        read_archetypes(Reading{files, numbers, problems, {}}, made);
        if (made.sounds) made.sounds->put(made.rows);
        for (const Problems::Wrong& w : problems.all()) wrong.push_back(w.id + ": " + w.what);
        tables.apply(made.rows.patches());
    }
    static const cube::Archetype& made_by(u32 item) {
        const cube::Swallowed* const its = of({cube::kSwallowed.begin(), cube::kSwallowed.end()}, item);
        return cube::kArchetypes[its ? its->archetype : 0];
    }
};
// An archetype of these items, with whatever else is said.
std::string archetype(const std::string& items, const std::string& more = {}, const std::string& attributes = "[]",
                      const std::string& hit = "\"block.anvil.land\"") {
    return "{\"items\":" + items + ",\"attribute_modifiers\":" + attributes +
           ",\"knockback_modifiers\":{\"horizontal_power\":2,\"vertical_power\":0.5},\"sound_settings\":{\"hit_sound\":" + hit +
           ",\"push_sound\":\"block.anvil.use\",\"push_sound_impulse_threshold\":0.25,\"push_sound_cooldown\":1e30}" +
           (more.empty() ? "" : "," + more) + "}";
}
std::string touch(const std::string& amount, const std::string& type = "cactus") {
    return "\"contact_damage\":{\"damage_type\":\"" + type + "\",\"attribute_to_source\":true,\"amount\":" + amount + "}";
}

}  // namespace

TEST(PackCubesOracle, OfTheJarsFilesAreTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_archetypes(jar.reading(), made);
    same_given(made.rows.made_for(cube::kGiven), cube::jar::kGiven);
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(cube::kTouches), cube::jar::kTouches));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(cube::kPlaces), cube::jar::kPlaces));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(cube::kArchetypes), cube::jar::kArchetypes));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(cube::kSwallowed), cube::jar::kSwallowed));
}

// The same files in a pack: each has the jar's row once more, and every item is of two that are the same.
TEST(PackCubesOracle, OfTheSameFilesInAPackAreTheSameRows) {
    oracle::Twice twice({"sulfur_cube_archetype"});
    Once made;
    read_archetypes(twice.reading(), made);
    const auto rows = made.rows.made_for(cube::kArchetypes);
    const auto given = made.rows.made_for(cube::kGiven);
    const auto touches = made.rows.made_for(cube::kTouches);
    constexpr u32 kJars = reg::sulfur_cube_archetype::kCount;
    ASSERT_EQ(rows.size(), 1 + 3 * kJars);  // (that of none, the jar's, the pack's, and those of both)
    const auto same = [](const Whole& a, const Whole& b) {
        EXPECT_TRUE(oracle::same_rows(std::span(&a.row, 1), std::span(&b.row, 1)));
        EXPECT_EQ(a.given, b.given);
        EXPECT_EQ(a.touches, b.touches);
        EXPECT_EQ(a.places, b.places);
    };
    for (u32 i = 1; i <= kJars; ++i)
        same(whole(rows[i + kJars], given.data(), touches.data()),
             whole(cube::jar::kArchetypes[i], cube::jar::kGiven, cube::jar::kTouches));
    const auto items = made.rows.made_for(cube::kSwallowed);
    ASSERT_EQ(items.size(), std::size(cube::jar::kSwallowed));
    for (const cube::Swallowed& jars : cube::jar::kSwallowed) {
        const cube::Swallowed* const now = of(items, jars.item);
        ASSERT_TRUE(now && now->swallowed && now->archetype > 2 * kJars) << jars.item;
        const cube::Archetype &both = rows[now->archetype], &one = cube::jar::kArchetypes[jars.archetype];
        EXPECT_EQ(both.given_count, 2 * one.given_count);
        EXPECT_EQ(both.touch_count, 2 * one.touch_count);
        EXPECT_EQ(both.place_count, 2 * one.place_count);
        EXPECT_EQ(both.fuse, one.fuse);
        EXPECT_EQ(both.hit_sound, one.hit_sound);
    }
}

TEST_F(PackCubes, AnItemOfTwoIsBoth) {
    const std::string gift =
        "[{\"attribute\":\"bounciness\",\"id\":\"x:mine\",\"amount\":0.5,\"operation\":\"add_multiplied_base\"}]";
    put("a", {"x/sulfur_cube_archetype/a.json=" + archetype("[\"diamond\",\"stick\"]", "\"buoyant\":true," + touch("3"), gift,
                                                            "{\"sound_id\":\"x:thud\",\"range\":40}"),
              "x/sulfur_cube_archetype/b.json=" +
                  archetype("\"diamond\"", touch("{\"type\":\"uniform\",\"min_inclusive\":1,\"max_exclusive\":4}", "on_fire") +
                                               ",\"explosion\":{\"power\":2147483647,\"causes_fire\":true,\"fuse\":7}")});
    read({"a"});
    EXPECT_EQ(wrong, Strings{});
    const cube::Archetype &stick = made_by(it::kStick), &diamond = made_by(it::kDiamond);
    EXPECT_TRUE(stick.buoyant && diamond.buoyant && stick.fuse == 0);
    ASSERT_EQ(stick.touch_count, 1);
    const cube::Touch& prick = cube::kTouches[stick.touch];
    EXPECT_TRUE(prick.type == proto::gen::damage::kCactus && prick.by_the_cube && prick.kind == cube::kAlways &&
                prick.amount[0] == 3);
    ASSERT_EQ(diamond.touch_count, 2);
    const cube::Touch& burn = cube::kTouches[diamond.touch + 1];
    EXPECT_TRUE(burn.kind == cube::kUniform && burn.amount[0] == 1 && burn.amount[1] == 4);
    EXPECT_TRUE(diamond.fuse == 7 && diamond.power == INT32_MAX && diamond.causes_fire);
    ASSERT_EQ(diamond.given_count, 1);
    EXPECT_EQ(std::string_view(cube::kGiven[diamond.given].id), "x:mine");
    EXPECT_EQ(cube::kGiven[diamond.given].attribute, proto::gen::attribute::kBounciness);
    EXPECT_EQ(cube::kGiven[diamond.given].operation, 1);
    // The last says how it is heard: of the one that both are, by the registry; of the first alone, a sound that it wrote out.
    EXPECT_EQ(diamond.hit_sound, snd::kBlockAnvilLand);
    ASSERT_GE(stick.hit_sound, proto::kFirstWrittenSound);
    const proto::WrittenSound* const thud = proto::written_sound(stick.hit_sound);
    ASSERT_NE(thud, nullptr);
    EXPECT_TRUE(thud->name == "x:thud" && thud->fixed && thud->range == 40.0f);
    // Neither is swallowed: that is a tag's to say. What is, and is of the jar's, is as it was.
    EXPECT_FALSE(of({cube::kSwallowed.begin(), cube::kSwallowed.end()}, it::kStick)->swallowed);
    EXPECT_TRUE(of({cube::kSwallowed.begin(), cube::kSwallowed.end()}, it::kStone)->swallowed);
    EXPECT_EQ(made_by(it::kTnt).fuse, 120);
    EXPECT_TRUE(std::ranges::is_sorted(cube::kSwallowed, {}, &cube::Swallowed::item));
}

// One of the jar's that says of no item any more, and one that a filter took: what was of it is swallowed still, and is of none.
TEST_F(PackCubes, WhatIsOfNoneIsSwallowedAllTheSame) {
    put("a", {"minecraft/sulfur_cube_archetype/explosive.json=" + archetype("[]")}, "^sulfur_cube_archetype/hot");
    read({"a"});
    EXPECT_EQ(wrong, Strings{});
    for (const u32 item : {it::kTnt, it::kMagmaBlock}) {
        const cube::Swallowed* const its = of({cube::kSwallowed.begin(), cube::kSwallowed.end()}, item);
        ASSERT_NE(its, nullptr);
        EXPECT_TRUE(its->swallowed && its->archetype == 0) << item;
    }
}

TEST_F(PackCubes, WhatIsNoArchetypeIsNamed) {
    const Strings files = {
        archetype("\"x:none\""),
        archetype("\"#x:none\""),
        archetype("\"stick\"", "\"explosion\":{\"power\":1,\"causes_fire\":true,\"fuse\":0}"),
        archetype("\"stick\"", "\"explosion\":{\"power\":-1,\"causes_fire\":true,\"fuse\":1}"),
        archetype("\"stick\"", touch("-1")),
        archetype("\"stick\"", touch("1", "x:none")),
        archetype("\"stick\"", touch("{\"type\":\"uniform\",\"min_inclusive\":2,\"max_exclusive\":2}")),
        archetype("\"stick\"", touch("{\"type\":\"clamped_normal\",\"mean\":1,\"deviation\":1,\"min\":-1,\"max\":2}")),
        archetype("\"stick\"", touch("{\"type\":\"trapezoid\",\"min\":1,\"max\":2,\"plateau\":3}")),
        archetype("\"stick\"", touch("{\"type\":\"x:other\"}")),
        archetype("\"stick\"", touch("\"1\"")),
        archetype("\"stick\"", {}, "[{\"attribute\":\"x:none\",\"id\":\"a\",\"amount\":1,\"operation\":\"add_value\"}]"),
        archetype("\"stick\"", {}, "[{\"attribute\":\"scale\",\"id\":\"a\",\"amount\":1,\"operation\":\"add\"}]"),
        archetype("\"stick\"", {}, "[]", "\"x:none\""),
        "{}"};
    Strings all;
    for (usize i = 0; i < files.size(); ++i) all.push_back("x/sulfur_cube_archetype/w" + std::to_string(i) + ".json=" + files[i]);
    all.push_back("x/sulfur_cube_archetype/right.json=" +
                  archetype("\"stick\"", touch("{\"type\":\"clamped_normal\",\"mean\":-9,\"deviation\":1,\"min\":0,\"max\":2}")));
    put("a", all);
    read({"a"});
    EXPECT_EQ(wrong.size(), files.size()) << testing::PrintToString(wrong);
    EXPECT_EQ(made_by(it::kStick).touch_count, 1);
}

// What a cube does where it goes: read as an enchantment's `location_changed`, of all archetypes once a pack says something of
// one.
TEST_F(PackCubes, WhatItDoesWhereItGoes) {
    const auto effects = [](const std::string& all) { return "\"location_based_effects\":" + all; };
    const std::string quick =
                          "{\"effect\":{\"type\":\"attribute\",\"id\":\"x:q\",\"attribute\":\"movement_speed\",\"amount\":0.5,"
                          "\"operation\":\"add_value\"},\"requirements\":{\"type\":\"weather_check\",\"raining\":true}}",
                      burns = "{\"effect\":{\"type\":\"ignite\",\"duration\":2}}";
    put("a", {"x/sulfur_cube_archetype/a.json=" + archetype("[\"stick\",\"diamond\"]", effects("[" + quick + "," + burns + "]")),
              "x/sulfur_cube_archetype/b.json=" + archetype("\"diamond\"", effects("[" + burns + "]")),
              "x/sulfur_cube_archetype/c.json=" + archetype("\"apple\"", effects("[]")),
              // A number that its context has not (ENCHANTED_LOCATION has no attacker); no effect at all; no list.
              "x/sulfur_cube_archetype/w0.json=" +
                  archetype("\"stick\"",
                            effects("[{\"effect\":{\"type\":\"ignite\",\"duration\":1},\"requirements\":{\"type\":"
                                    "\"int_value_check\",\"value\":{\"type\":\"score\",\"target\":\"attacker\",\"score\":\"a\"},"
                                    "\"range\":1}}]")),
              "x/sulfur_cube_archetype/w1.json=" + archetype("\"stick\"", effects("[{}]")),
              "x/sulfur_cube_archetype/w2.json=" + archetype("\"stick\"", effects("{}"))});
    read({"a"});
    EXPECT_EQ(wrong.size(), 3u) << testing::PrintToString(wrong);
    ASSERT_NE(made.start.effects, nullptr);
    const auto& cubes = made.start.effects->cubes;
    const auto number = [](std::string_view id) { return reg::find(reg::registries[reg::sulfur_cube_archetype::kRegistry], id); };
    ASSERT_GT(cubes.size(), number("x:c"));
    using Does = proto::gen::combat::Does;
    const auto does = [&](std::string_view id) { return cubes[number(id)]; };
    ASSERT_TRUE(does("x:a") && does("x:b") && does("minecraft:cold"));
    EXPECT_TRUE(!does("x:c") && !does("minecraft:hot") && !does("x:w0"));
    const auto& list = does("x:a")->effects_of(Does::kDoesLocationChanged);
    ASSERT_EQ(list.size(), 2u);
    EXPECT_TRUE(list[0].effect.kind == EntityEffect::kAttribute && !list[0].needs.condition.empty());
    EXPECT_TRUE(list[1].effect.kind == EntityEffect::kIgnite && list[1].needs.condition.empty());
    EXPECT_TRUE(does("minecraft:cold")->of_the_jar && !does("x:a")->of_the_jar);
    EXPECT_EQ(does("minecraft:cold")->effects_of(Does::kDoesLocationChanged)[0].effect.kind, EntityEffect::kReplaceDisk);
    // The rows say of which archetypes there is something: of a diamond two, of blue ice the jar's, of an apple none.
    const cube::Archetype &stick = made_by(it::kStick), &diamond = made_by(it::kDiamond), &ice = made_by(it::kBlueIce);
    ASSERT_TRUE(stick.place_count == 1 && diamond.place_count == 2 && ice.place_count == 1);
    EXPECT_EQ(made_by(it::kApple).place_count, 0);
    EXPECT_TRUE(cube::kPlaces[stick.place].archetype == number("x:a") && !cube::kPlaces[stick.place].disk);
    EXPECT_EQ(cube::kPlaces[diamond.place + 1].archetype, number("x:b"));
    EXPECT_TRUE(cube::kPlaces[ice.place].archetype == number("minecraft:cold") && cube::kPlaces[ice.place].disk);
}

// A sound that is not said is none (Optional): it is hit and pushed in silence.
TEST_F(PackCubes, ASoundMayBeNone) {
    put("a", {"x/sulfur_cube_archetype/a.json={\"items\":\"stick\",\"attribute_modifiers\":[],\"knockback_modifiers\":{"
              "\"horizontal_power\":1,\"vertical_power\":1},\"sound_settings\":{\"push_sound_impulse_threshold\":1,"
              "\"push_sound_cooldown\":1}}"});
    read({"a"});
    EXPECT_EQ(wrong, Strings{});
    EXPECT_TRUE(made_by(it::kStick).hit_sound == proto::gen::mobs::kNoSound &&
                made_by(it::kStick).push_sound == proto::gen::mobs::kNoSound);
}

// How much a touch hurts, of the kinds that no file of the jar's has: each field is where ball::sample looks for it.
TEST_F(PackCubes, EachAmountIsWhereItIsDrawnFrom) {
    const std::string normal = "{\"type\":\"clamped_normal\",\"mean\":1,\"deviation\":2,\"min\":3,\"max\":4}",
                      trapezoid = "{\"type\":\"trapezoid\",\"min\":1,\"max\":5,\"plateau\":2}";
    put("a", {"x/sulfur_cube_archetype/a.json=" + archetype("\"stick\"", touch(normal)),
              "x/sulfur_cube_archetype/b.json=" + archetype("\"stick\"", touch(trapezoid))});
    read({"a"});
    EXPECT_TRUE(wrong.empty()) << testing::PrintToString(wrong);
    const cube::Archetype& stick = made_by(it::kStick);
    ASSERT_EQ(stick.touch_count, 2);
    const cube::Touch &one = cube::kTouches[stick.touch], &other = cube::kTouches[stick.touch + 1];
    EXPECT_EQ(one.kind, cube::kClampedNormal);
    EXPECT_TRUE(one.amount[0] == 1.0f && one.amount[1] == 2.0f && one.amount[2] == 3.0f && one.amount[3] == 4.0f);
    EXPECT_EQ(other.kind, cube::kTrapezoid);
    EXPECT_TRUE(other.amount[0] == 1.0f && other.amount[1] == 5.0f && other.amount[2] == 2.0f);
}

// What a cube is given is under the bound of all that give an entity modifiers: of one archetype, and of all that an item is of.
TEST_F(PackCubes, NoMoreModifiersThanAnEntityHas) {
    const auto gifts = [](int n, usize length) {
        std::string out = "[";
        for (int i = 0; i < n; ++i)
            out += std::string(i ? "," : "") +
                   "{\"attribute\":\"scale\",\"amount\":0,\"operation\":\"add_value\",\"id\":\"x:" + std::to_string(i) +
                   std::string(length, 'a') + "\"}";
        return out + "]";
    };
    put("a", {"x/sulfur_cube_archetype/a.json=" + archetype("\"stick\"", {}, gifts(40, 100)),
              "x/sulfur_cube_archetype/b.json=" + archetype("[\"stick\",\"dirt\"]", {}, gifts(40, 100)),
              "x/sulfur_cube_archetype/c.json=" + archetype("\"diamond\"", {}, gifts(1, 32'768)),
              "x/sulfur_cube_archetype/d.json=" + archetype("\"diamond\"", {}, gifts(300, 10))});
    read({"a"});
    ASSERT_EQ(wrong.size(), 3u) << testing::PrintToString(wrong);  // (of a and b together a stick would have 10 000)
    EXPECT_EQ(wrong[0].substr(0, 4), "x:b:");
    EXPECT_EQ(made_by(it::kStick).given_count, 40);
    EXPECT_EQ(made_by(it::kDiamond).given_count, 0);
}

// A cube hurts whoever touches it by each: an item is of no more of them than that may take.
TEST_F(PackCubes, ThereIsAnEndOfThem) {
    Strings files;
    for (int i = 0; i < 66; ++i)
        files.push_back("x/sulfur_cube_archetype/n" + std::to_string(i) + ".json=" + archetype("\"stick\"", touch("1")));
    put("a", files);
    read({"a"});
    EXPECT_EQ(wrong.size(), 2u);
    EXPECT_EQ(made_by(it::kStick).touch_count, 64);
}
