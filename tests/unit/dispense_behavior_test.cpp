// SPDX-License-Identifier: GPL-3.0-or-later
// `dispense_behavior` (DispenseBehavior, DispenseBehaviorTypes, ProjectileDispenseBehavior: the 26.4 jar): the tag a client and a
// file have it as, what a stack says, and what is no behaviour.
#include <gtest/gtest.h>

#include <limits>

#include "item/codec.hpp"
#include "item/dispense_behavior.hpp"
#include "proto/registries.hpp"
#include "stack_bytes.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace {

using namespace stack_bytes;
using item::Dispense;
using item::DispenseBehavior;
using item::DispensedBy;
using item::DrawnFloat;
using item::ItemStack;
using item::Verdict;
namespace comp = proto::gen::component;
namespace it = proto::gen::item;
namespace reg = proto::reg;

// A tag in its network form, by hand.
Bytes text16(std::string_view s) { return Bytes{0, static_cast<u8>(s.size())} + Bytes(s.begin(), s.end()); }
Bytes name_tag(std::string_view s) { return Bytes{8} + text16(s); }  // a TAG_String
Bytes field(u8 type, std::string_view key) { return Bytes{type} + text16(key); }

// The component goes to a client as a tag (it has no stream codec of its own: ByteBufCodecs.fromCodecWithRegistries).
TEST(DispenseBehavior, AClientsBytes) {
    const Bytes egg = name_tag("minecraft:spawn_egg");
    expect_kept(comp::kDispenseBehavior, egg, egg);
    expect_kept(comp::kDispenseBehavior, name_tag("spawn_egg"), egg);
    // A list of one's own: TAG_List of compounds, an entry each.
    const Bytes drops = Bytes{9, 10, 0, 0, 0, 1} + field(8, "type") + text16("minecraft:drop_item") + Bytes{0};
    expect_kept(comp::kDispenseBehavior, drops, drops);
    const Bytes nothing = {9, 0, 0, 0, 0, 0};  // (it does nothing: not even drop)
    expect_kept(comp::kDispenseBehavior, nothing, nothing);
    EXPECT_EQ(kept(comp::kDispenseBehavior, name_tag("minecraft:no_such")).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kDispenseBehavior, name_tag("No Id")).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kDispenseBehavior, {3, 0, 0, 0, 1}).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kDispenseBehavior, {}).verdict, Verdict::kMalformed);
    EXPECT_EQ(kept(comp::kDispenseBehavior, Bytes(egg.begin(), egg.end() - 1)).verdict, Verdict::kMalformed);
}

// Numbers that no text says, in a client's bytes: a range asks by Float.compareTo - no NaN, and -0.0 is under 0.0 -, a uniform
// draw by "max <= min", which a NaN is not.
TEST(DispenseBehavior, WhatIsNoNumber) {
    const auto shot = [](float uncertainty, float low, float high) {
        const Bytes three = Bytes{9} + text16("offset") + Bytes{6, 0, 0, 0, 3} + Bytes(24, 0);
        const Bytes heard = Bytes{10} + text16("sound") + field(8, "sound") + text16("minecraft:entity.pig.ambient") +
                            field(5, "volume") + f32(1.0f) + Bytes{10} + text16("pitch") + field(8, "type") +
                            text16("minecraft:uniform") + field(5, "min_inclusive") + f32(low) + field(5, "max_exclusive") +
                            f32(high) + Bytes{0, 0};
        return kept(comp::kDispenseBehavior, Bytes{9, 10, 0, 0, 0, 1} + field(8, "type") + text16("minecraft:shoot_projectile") +
                                                 three + field(6, "scale") + Bytes(8, 0) + field(5, "uncertainty") +
                                                 f32(uncertainty) + field(5, "power") + f32(1.0f) + heard + Bytes{0})
            .verdict;
    };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(shot(0.0f, 1.0f, 2.0f), Verdict::kOk);
    EXPECT_EQ(shot(-0.0f, 1.0f, 2.0f), Verdict::kMalformed);
    EXPECT_EQ(shot(nan, 1.0f, 2.0f), Verdict::kMalformed);
    EXPECT_EQ(shot(0.0f, 2.0f, 2.0f), Verdict::kMalformed);
    EXPECT_EQ(shot(0.0f, nan, 2.0f), Verdict::kOk);
    EXPECT_EQ(shot(0.0f, 1.0f, nan), Verdict::kOk);
}

TEST(DispenseBehavior, AsTags) {
    EXPECT_EQ(through(comp::kDispenseBehavior, "honeycomb"), "\"minecraft:honeycomb\"");
    EXPECT_EQ(through(comp::kDispenseBehavior, "[]"), "[]");
    // Of a projectile all is said; what it is heard by may be left out. A volume and a pitch are numbers, or drawn.
    EXPECT_EQ(through(comp::kDispenseBehavior,
                      "[{type:shoot_projectile,offset:[0,0.5,-1],scale:1,uncertainty:6,power:1.5},{type:transform_block,"
                      "transformer:axe}]"),
              "[{offset:[0.0d,0.5d,-1.0d],power:1.5f,scale:1.0d,type:\"minecraft:shoot_projectile\",uncertainty:6.0f},"
              "{transformer:\"minecraft:axe\",type:\"minecraft:transform_block\"}]");
    EXPECT_EQ(
        through(comp::kDispenseBehavior,
                "[{type:shoot_projectile,offset:[0d,0d,0d],scale:1d,uncertainty:0,power:128,sound:{sound:{sound_id:\"a:b\"},"
                "volume:2,pitch:{type:uniform,min_inclusive:0.5,max_exclusive:1.5}}}]"),
        "[{offset:[0.0d,0.0d,0.0d],power:128.0f,scale:1.0d,sound:{pitch:{max_exclusive:1.5f,min_inclusive:0.5f,type:"
        "\"minecraft:uniform\"},sound:{sound_id:\"a:b\"},volume:2.0f},type:\"minecraft:shoot_projectile\",uncertainty:"
        "0.0f}]");
    const std::string shot = "type:shoot_projectile,offset:[0d,0d,0d],scale:1d,";
    for (const std::string& wrong : std::vector<std::string>{
             "5", "{}", "{type:drop_item}", "[{}]", "[{type:explode}]", "[drop_item]", "[{type:transform_block}]",
             "[{type:transform_block,transformer:sword}]", "[{" + shot + "power:1}]", "[{" + shot + "uncertainty:1}]",
             "[{" + shot + "uncertainty:-0.5,power:1}]", "[{" + shot + "uncertainty:-0.0f,power:1}]",
             "[{" + shot + "uncertainty:1,power:128.5}]",
             "[{type:shoot_projectile,offset:[0d,0d],scale:1d,uncertainty:1,power:1}]",
             "[{type:shoot_projectile,scale:1d,uncertainty:1,power:1}]",
             "[{" + shot + "uncertainty:1,power:1,sound:\"entity.pig.ambient\"}]",
             "[{" + shot + "uncertainty:1,power:1,sound:{sound:\"no.such\",volume:1,pitch:1}}]",
             "[{" + shot + "uncertainty:1,power:1,sound:{sound:\"entity.pig.ambient\",volume:1}}]",
             "[{" + shot +
                 "uncertainty:1,power:1,sound:{sound:\"entity.pig.ambient\",volume:{type:uniform,min_inclusive:1,"
                 "max_exclusive:1},pitch:1}}]"})
        EXPECT_EQ(through(comp::kDispenseBehavior, wrong), "malformed") << wrong;
    // (mcproto.py's hash_ops of what the Codec encodes)
    EXPECT_EQ(hash_of(comp::kDispenseBehavior, "spawn_egg"), 0x918211cdu);
    EXPECT_EQ(hash_of(comp::kDispenseBehavior,
                      "[{type:shoot_projectile,offset:[0,0.1,-1.5],scale:0.7,uncertainty:6,power:1.1f,sound:{sound:\"entity.pig."
                      "ambient\",volume:1,pitch:{type:uniform,min_inclusive:0.5f,max_exclusive:1.5f}}},{type:transform_block,"
                      "transformer:honeycomb},{type:drop_item}]"),
              0xf8d5aef6u);
}

// A dispenser goes through all of them each time: there is an end to it here.
TEST(DispenseBehavior, AListHasAnEnd) {
    const auto many = [](u32 n) {
        std::string s = "[";
        for (u32 i = 0; i < n; ++i) s += i ? ",{type:shear}" : "{type:shear}";
        return s + "]";
    };
    EXPECT_NE(through(comp::kDispenseBehavior, many(item::kMostDispenseBehaviors)), "unsupported");
    EXPECT_EQ(through(comp::kDispenseBehavior, many(item::kMostDispenseBehaviors + 1)), "unsupported");
}

u32 entry(std::string_view name) { return reg::find(reg::registries[reg::dispense_behavior::kRegistry], name); }

TEST(DispenseBehavior, WhatAStackSaysOfItself) {
    const auto of = [](const char* snbt) { return item::dispense_behavior_of(stack(snbt)); };
    const auto names = [](const DispensedBy& by, std::string_view name) {
        return by.state == DispensedBy::kEntry && by.entry == entry(name);
    };
    // An item's own: every one names a file of the jar's.
    EXPECT_TRUE(names(item::dispense_behavior_of(ItemStack(it::kStone, 1)), "minecraft:default"));
    EXPECT_TRUE(names(item::dispense_behavior_of(ItemStack(it::kHoneycomb, 1)), "minecraft:honeycomb"));
    EXPECT_TRUE(names(item::dispense_behavior_of(ItemStack(it::kFrostbiteSpawnEgg, 1)), "minecraft:spawn_egg"));
    EXPECT_TRUE(names(item::dispense_behavior_of(ItemStack(it::kIceBall, 1)), "minecraft:default_projectile"));
    EXPECT_EQ(item::dispense_behavior_of(ItemStack()).state, DispensedBy::kNone);
    // Another's, none, and a list of its own - which another patch leaves alone.
    EXPECT_TRUE(names(of("{id:stone,components:{dispense_behavior:tnt}}"), "minecraft:tnt"));
    EXPECT_TRUE(names(of("{id:shears,components:{damage:3}}"), "minecraft:shears"));
    EXPECT_EQ(of("{id:stone,components:{\"!dispense_behavior\":{}}}").state, DispensedBy::kNone);
    std::vector<DispenseBehavior> all;
    const ItemStack own = stack(
        "{id:stick,components:{dispense_behavior:[{type:shoot_projectile,offset:[1,2,3],scale:0.5,uncertainty:4,power:2,sound:"
        "{sound:\"entity.pig.ambient\",volume:0.25,pitch:{type:trapezoid,min:1,max:3,plateau:1}}},{type:transform_block,"
        "transformer:shovel},{type:drop_item}]}}");
    const DispensedBy by = item::dispense_behavior_of(own);
    ASSERT_EQ(by.state, DispensedBy::kList);
    ASSERT_TRUE(by.behaviors(all));
    ASSERT_EQ(all.size(), 3u);
    EXPECT_EQ(all[0].type, Dispense::kShootProjectile);
    EXPECT_TRUE(all[0].offset[0] == 1.0 && all[0].offset[1] == 2.0 && all[0].offset[2] == 3.0 && all[0].scale == 0.5);
    EXPECT_TRUE(all[0].uncertainty == 4.0f && all[0].power == 2.0f && all[0].has_sound());
    EXPECT_EQ(all[0].sound().id, proto::gen::sound::kEntityPigAmbient);
    EXPECT_TRUE(all[0].volume.kind == DrawnFloat::kConstant && all[0].volume.v[0] == 0.25f);
    EXPECT_TRUE(all[0].pitch.kind == DrawnFloat::kTrapezoid && all[0].pitch.v[0] == 1.0f && all[0].pitch.v[1] == 3.0f &&
                all[0].pitch.v[2] == 1.0f);
    EXPECT_TRUE(all[1].type == Dispense::kTransformBlock && all[1].transformer == reg::block_transformer::kShovel);
    EXPECT_TRUE(all[2].type == Dispense::kDropItem && !all[2].has_sound());
    // What names an entry is no list, and has none to read.
    EXPECT_FALSE(of("{id:stone,components:{dispense_behavior:tnt}}").behaviors(all));
    EXPECT_TRUE(all.empty());
}

}  // namespace
