// SPDX-License-Identifier: GPL-3.0-or-later
// What is left of a stack that the world has kept as a tag when something in it is wrong (item/codec.hpp: `partial`):
// DataFixerUpper's partial results, which TagValueInput.read takes. What is `left` in each row is what a vanilla 26.4 server had
// of what was `said`, asked with
// `/summon item` and `/data get entity` - tools/vanilla/record_steps/kept.py plays the same rows on both servers.
#include <gtest/gtest.h>

#include <string>

#include "nbt/ops.hpp"
#include "stack_bytes.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace {

using namespace stack_bytes;
using item::ItemStack;
using item::Verdict;
namespace comp = proto::gen::component;

struct Row {
    u32 type;
    const char* said;
    const char* left;    // "": the stack has no such component
    bool right = false;  // there is no mistake in it that anybody complains of: a command takes it too, and has the same of it
};
// clang-format off
constexpr Row kRows[] = {
    {comp::kLore, R"(["one",5,{text:"two",color:"nocolour",bold:1b},{text:"three",extra:[5,"four"]},{},["five",5],[5],{translate:"six",with:["a",{},"b"]},{type:"translatable",translate:"seven",with:["a",{},"b"]},{type:"translatable",translate:"eight",with:5,fallback:5}])",
     R"(["one",{text:"two",bold:1b},{extra:["four"],text:"three"},"five",{with:["a","b"],translate:"seven"},{translate:"eight"}])"},
    {comp::kLore, R"(5)",
     R"()"},
    {comp::kLore, R"([5])",
     R"()"},
    {comp::kLore, R"([{text:"a",extra:[5]},{text:"b",extra:[]},{text:"c",extra:5}])",
     R"(["a","b","c"])"},
    {comp::kLore, R"([{type:"nope",text:"a"},{type:"text",translate:"a"},{keybind:"key.jump",italic:"x"},{score:{name:"a"}},{type:"selector",selector:"@s",separator:5},{selector:"@s",separator:5},{type:"nbt",nbt:"a",storage:"b:c",separator:{},interpret:"x"},{nbt:"a",storage:"b:c",separator:["x",5]}])",
     R"([{keybind:"key.jump"},{selector:"@s"},{nbt:"a",storage:"b:c"},{nbt:"a",storage:"b:c"}])"},
    {comp::kCustomName, R"({text:"a",click_event:{action:"nope"},hover_event:{action:"show_item",id:"stone",count:100,components:{damage:-1,rarity:"epic"}},font:"no font!",insertion:5,shadow_color:"x",underlined:1b})",
     R"({underlined:1b,text:"a",hover_event:{components:{"minecraft:rarity":"epic"},action:"show_item",id:"minecraft:stone"}})"},
    {comp::kCustomName, R"({text:"a",hover_event:{action:"show_entity",id:"pig",uuid:[I;1,2,3,4],name:5}})",
     R"({text:"a",hover_event:{action:"show_entity",id:"minecraft:pig",uuid:[I;1,2,3,4]}})"},
    {comp::kCustomName, R"({text:"a",hover_event:{action:"show_entity",id:"nope",uuid:[I;1,2,3,4]},click_event:{action:"change_page",page:0}})",
     R"("a")"},
    {comp::kCustomName, R"({text:"a",hover_event:{action:"show_text",value:["b",5]}})",
     R"({text:"a",hover_event:{action:"show_text",value:"b"}})"},
    {comp::kCustomName, R"({text:"a",hover_event:{action:"show_text",value:5}})",
     R"("a")"},
    {comp::kCustomName, R"({type:"object",object:"atlas",atlas:5,sprite:"a",fallback:5})",
     R"({sprite:"minecraft:a"})"},
    {comp::kCustomName, R"({object:"atlas",atlas:5,sprite:"a"})",
     R"()"},
    {comp::kCustomName, R"({sprite:"a",atlas:5})",
     R"()"},
    {comp::kCustomName, R"({type:"object",object:"player",player:{name:"a",texture:5},hat:"x"})",
     R"({player:{name:"a"}})"},
    {comp::kCustomName, R"(5)",
     R"()"},
    {comp::kItemName, R"(["a",[]])",
     R"("a")"},
    {comp::kWritableBookContent, R"({pages:["a",5,{raw:"b",filtered:5},{raw:5}]})",
     R"({pages:[{raw:"a"},{raw:"b"}]})"},
    {comp::kWritableBookContent, R"({pages:5})",
     R"({})"},
    {comp::kWritableBookContent, R"(5)",
     R"()"},
    {comp::kWrittenBookContent, R"({title:"t",author:"a",generation:9,pages:["x",5,{raw:"y",filtered:5},{raw:5}],resolved:"x"})",
     R"({pages:[{raw:"x"},{raw:"y"}],author:"a",title:{raw:"t"}})"},
    {comp::kWrittenBookContent, R"({title:{raw:"t",filtered:5},author:"a"})",
     R"({author:"a",title:{raw:"t"}})"},
    {comp::kWrittenBookContent, R"({title:5,author:"a"})",
     R"()"},
    {comp::kWrittenBookContent, R"({title:"t"})",
     R"()"},
    {comp::kSignTextFront, R"({messages:["a","b","c","d","e"],color:"nope",has_glowing_text:"x"})",
     R"({has_glowing_text:0b,color:"black",messages:["a","b","c","d"]})"},
    {comp::kSignTextFront, R"({messages:["a","b","c",5]})",
     R"()"},
    {comp::kSignTextFront, R"({messages:["a","b","c","d"],filtered_messages:["e","f","g",5]})",
     R"({has_glowing_text:0b,color:"black",messages:["a","b","c","d"]})", true},
    {comp::kSignTextFront, R"({messages:["a","b",5,"c","d"]})",
     R"({has_glowing_text:0b,color:"black",messages:["a","b","c","d"]})"},
    {comp::kPotionContents, R"({custom_effects:[{id:speed,duration:200},{id:nope},{id:haste,amplifier:1,hidden_effect:5},5,{id:luck,duration:"x",ambient:"x",show_icon:0b}]})",
     R"({custom_effects:[{duration:200,show_icon:1b,id:"minecraft:speed"},{show_icon:1b,amplifier:1b,id:"minecraft:haste"},{show_icon:0b,id:"minecraft:luck"}]})"},
    {comp::kPotionContents, R"({potion:nope,custom_color:"x",custom_effects:5,custom_name:5})",
     R"({})"},
    {comp::kPotionContents, R"({potion:swiftness,custom_effects:[5]})",
     R"({potion:"minecraft:swiftness"})"},
    {comp::kPotionContents, R"(nope)",
     R"()"},
    {comp::kSuspiciousStewEffects, R"([{id:speed},{id:nope},{id:haste,duration:"x"}])",
     R"([{id:"minecraft:speed"},{id:"minecraft:haste"}])"},
    {comp::kSuspiciousStewEffects, R"(5)",
     R"()"},
    {comp::kConsumable, R"({consume_seconds:-1,animation:nope,sound:nope,has_consume_particles:"x",on_consume_effects:[{type:nope},{type:apply_effects,effects:[{id:speed},{id:nope}],probability:2},{type:apply_effects},{type:teleport_randomly,diameter:-1},{type:remove_effects,effects:[speed,nope]},{type:remove_effects,effects:nope},{type:play_sound,sound:nope}]})",
     R"({on_consume_effects:[{effects:[{show_icon:1b,id:"minecraft:speed"}],type:"minecraft:apply_effects"},{type:"minecraft:teleport_randomly"},{effects:"minecraft:speed",type:"minecraft:remove_effects"}]})"},
    {comp::kConsumable, R"({consume_seconds:2,on_consume_effects:5})",
     R"({consume_seconds:2.0f})"},
    {comp::kConsumable, R"(5)",
     R"()"},
    {comp::kDeathProtection, R"({death_effects:5})",
     R"({})"},
    {comp::kDeathProtection, R"({death_effects:[{type:clear_all_effects},5]})",
     R"({death_effects:[{type:"minecraft:clear_all_effects"}]})"},
    {comp::kFood, R"({nutrition:1,saturation:1,can_always_eat:"x"})",
     R"({saturation:1.0f,nutrition:1})"},
    {comp::kFood, R"({nutrition:-1,saturation:1})",
     R"()"},
    {comp::kFood, R"({nutrition:1})",
     R"()"},
    {comp::kAttributeModifiers, R"([{type:armor,id:a,amount:1,operation:add_value},{type:nope,id:b,amount:1,operation:add_value},{type:armor,id:c,amount:2,operation:add_value,slot:nope,display:{type:override}},{type:armor,id:d,amount:3,operation:add_value,slot:head,display:{type:override,value:["x",5]}},{type:armor,id:e,amount:4,operation:add_value,display:5},{type:armor,id:f,amount:"x",operation:add_value}])",
     R"([{amount:1.0d,id:"minecraft:a",type:"minecraft:armor",operation:"add_value"},{amount:2.0d,id:"minecraft:c",type:"minecraft:armor",operation:"add_value"},{amount:3.0d,display:{type:"override",value:"x"},id:"minecraft:d",slot:"head",type:"minecraft:armor",operation:"add_value"},{amount:4.0d,id:"minecraft:e",type:"minecraft:armor",operation:"add_value"}])"},
    {comp::kEquippable, R"({slot:head,equip_sound:nope,asset_id:5,camera_overlay:"No!",allowed_entities:[pig,nope],swappable:"x",damage_on_hurt:0b})",
     R"({allowed_entities:"minecraft:pig",slot:"head",damage_on_hurt:0b})"},
    {comp::kEquippable, R"({slot:nope})",
     R"()"},
    {comp::kEquippable, R"({slot:head,allowed_entities:"#nope"})",
     R"({slot:"head"})"},
    {comp::kEquippable, R"({slot:head,allowed_entities:[nope]})",
     R"({allowed_entities:[],slot:"head"})"},
    {comp::kTool, R"({rules:[{blocks:stone,speed:-1},{blocks:nope,speed:2},{blocks:[stone,nope],correct_for_drops:"x"},{speed:1}],default_mining_speed:"x",damage_per_block:-1,can_destroy_blocks_in_creative:0b})",
     R"({can_destroy_blocks_in_creative:0b,rules:[{blocks:"minecraft:stone"},{blocks:"minecraft:stone"}]})"},
    {comp::kTool, R"({rules:5})",
     R"()"},
    {comp::kTool, R"({})",
     R"()"},
    {comp::kWeapon, R"({item_damage_per_attack:-1,disable_blocking_for_seconds:-1})",
     R"({})"},
    {comp::kWeapon, R"({item_damage_per_attack:3,disable_blocking_for_seconds:"x"})",
     R"({item_damage_per_attack:3})"},
    {comp::kUseCooldown, R"({seconds:1,cooldown_group:"No!"})",
     R"({seconds:1.0f})"},
    {comp::kUseCooldown, R"({seconds:0})",
     R"()"},
    {comp::kUseEffects, R"({can_sprint:1b,speed_multiplier:5,interact_vibrations:"x"})",
     R"({can_sprint:1b})"},
    {comp::kAttackRange, R"({min_reach:-1,max_reach:70,hitbox_margin:0.5,mob_factor:3})",
     R"({hitbox_margin:0.5f})"},
    {comp::kKineticWeapon, R"({delay_ticks:-1,contact_cooldown_ticks:5,damage_conditions:{max_duration_ticks:5,min_speed:"x"},knockback_conditions:{max_duration_ticks:-1}})",
     R"({contact_cooldown_ticks:5,damage_conditions:{max_duration_ticks:5}})"},
    {comp::kPiercingWeapon, R"({deals_knockback:"x",sound:nope,dismounts:1b})",
     R"({dismounts:1b})"},
    {comp::kAttackAnimation, R"({type:nope,duration:-1})",
     R"()"},
    {comp::kAttackAnimation, R"({type:stab,duration:-1})",
     R"({type:"stab"})"},
    {comp::kBlocksAttacks, R"({block_delay_seconds:-1,damage_reductions:[{base:1,factor:0.5,horizontal_blocking_angle:-5},{base:1}],item_damage:{threshold:1},bypassed_by:nope})",
     R"({damage_reductions:[{factor:0.5f,base:1.0f}]})"},
    {comp::kBlocksAttacks, R"({damage_reductions:5,block_delay_seconds:1,item_damage:5,block_sound:5})",
     R"({block_delay_seconds:1.0f})"},
    {comp::kBlocksAttacks, R"({damage_reductions:[5],bypassed_by:[cactus,nope]})",
     R"({bypassed_by:"minecraft:cactus",damage_reductions:[]})"},
    {comp::kRepairable, R"({items:[stone,nope]})",
     R"({items:"minecraft:stone"})"},
    {comp::kRepairable, R"({items:nope})",
     R"()"},
    {comp::kDamageResistant, R"({types:"#nope"})",
     R"()"},
    {comp::kDamageResistant, R"({types:[cactus,nope]})",
     R"({types:"minecraft:cactus"})"},
    {comp::kMobVisibility, R"({targeting_entity_types:[pig,nope],visibility:0.5})",
     R"({visibility:0.5f,targeting_entity_types:"minecraft:pig"})"},
    {comp::kMobVisibility, R"({targeting_entity_types:pig,visibility:11})",
     R"()"},
    {comp::kEnchantments, R"({sharpness:3,nope:1,smite:300,looting:"x"})",
     R"({"minecraft:sharpness":3})"},
    {comp::kEnchantments, R"(5)",
     R"()"},
    {comp::kTrim, R"({material:iron,pattern:nope})",
     R"()"},
    {comp::kFireworks, R"({flight_duration:"x",explosions:[{shape:star,colors:[1,"x",2],has_trail:"x",has_twinkle:1b},{shape:nope}]})",
     R"({explosions:[{shape:"star",colors:[1,2],has_twinkle:1b}]})"},
    {comp::kFireworks, R"({flight_duration:2,explosions:5})",
     R"({flight_duration:2b})"},
    {comp::kFireworkExplosion, R"({shape:star,colors:5,fade_colors:[1]})",
     R"({fade_colors:[1],shape:"star"})"},
    {comp::kFireworkExplosion, R"({shape:nope})",
     R"()"},
    {comp::kBannerPatterns, R"([{pattern:globe,color:red},{pattern:nope,color:red},{pattern:creeper,color:nope}])",
     R"([{color:"red",pattern:"minecraft:globe"}])"},
    {comp::kBlockState, R"({facing:"north",half:5})",
     R"({facing:"north"})"},
    {comp::kBlockState, R"(5)",
     R"()"},
    {comp::kCustomModelData, R"({floats:[1,"x"],flags:5,strings:["a",5],colors:[1,[0.5,0.5,0.5],"x",[1.0,1.0],[0.25,0.5,0.75,1.0]]})",
     R"({floats:[1.0f],strings:["a"],colors:[1,-8421505,-12615745]})"},
    {comp::kDyedColor, R"([0.5,0.5,0.5,0.5])",
     R"(-8421505)"},
    {comp::kDyedColor, R"([0.5,0.5])",
     R"()"},
    {comp::kTooltipDisplay, R"({hide_tooltip:"x",split_lines:0b,hidden_components:[damage,nope,lore]})",
     R"({split_lines:0b,hidden_components:["minecraft:damage","minecraft:lore"]})"},
    {comp::kTooltipDisplay, R"({hidden_components:5})",
     R"()"},
    {comp::kMapDecorations, R"({a:{type:red_x,x:1,z:2,rotation:3},b:{type:nope,x:1,z:2,rotation:3},c:5})",
     R"({a:{rotation:3.0f,x:1.0d,z:2.0d,type:"minecraft:red_x"}})"},
    {comp::kDebugStickState, R"({oak_stairs:facing,stone:facing,nope:a,dirt:5})",
     R"({"minecraft:oak_stairs":"facing"})"},
    {comp::kProfile, R"({name:"a b"})",
     R"()"},
    {comp::kProfile, R"({id:[I;1,2,3,4],name:"n",properties:[{name:"a",value:"b"},{name:5,value:"c"},{name:"d",value:"e",signature:5}]})",
     R"({name:"n",id:[I;1,2,3,4],properties:[{name:"a",value:"b"},{name:"d",value:"e"}]})"},
    {comp::kProfile, R"({id:[I;1,2,3,4],name:"n",properties:5})",
     R"({name:"n",id:[I;1,2,3,4]})"},
    {comp::kProfile, R"({id:[I;1,2,3,4],name:"n",properties:{a:["b",5],c:5}})",
     R"({name:"n",id:[I;1,2,3,4],properties:[{name:"a",value:"b"}]})"},
    {comp::kProfile, R"({name:"n",properties:5})",
     R"()"},
    {comp::kProfile, R"({id:[I;1,2,3],name:"n"})",
     R"()"},
    {comp::kProfile, R"({id:[1,2,3,4,5],name:"n",properties:[{name:"a",value:"b"}]})",
     R"({name:"n",id:[I;1,2,3,4],properties:[{name:"a",value:"b"}]})"},
    {comp::kProfile, R"({name:"n",texture:"No!",cape:"a",model:nope})",
     R"({name:"n",cape:"minecraft:a"})"},
    {comp::kProfile, R"("a b")",
     R"()"},
    {comp::kContainer, R"([{slot:0,item:{id:stone}},{slot:300,item:{id:stone}},{slot:2,item:{id:stone,count:100,components:{damage:-1,rarity:"epic",nope:1}}},{slot:3,item:{id:nope}},{slot:4,item:{id:dirt,components:5}}])",
     R"([{item:{id:"minecraft:stone"},slot:0},{item:{components:{"minecraft:rarity":"epic"},id:"minecraft:stone"},slot:2},{item:{id:"minecraft:dirt"},slot:4}])"},
    {comp::kBundleContents, R"([{id:stone},{id:nope},{id:dirt,count:"x"},5])",
     R"([{id:"minecraft:stone"},{id:"minecraft:dirt"}])"},
    {comp::kChargedProjectiles, R"([{id:arrow},{id:nope}])",
     R"([{id:"minecraft:arrow"}])"},
    {comp::kPotDecorations, R"({back:{id:nope},left:{id:brick}})",
     R"({left:{id:"minecraft:brick"}})"},
    {comp::kUseRemainder, R"({id:stone,count:0})",
     R"({id:"minecraft:stone"})"},
    {comp::kUseRemainder, R"({id:nope})",
     R"()"},
    {comp::kSulfurCubeContent, R"({id:stone,count:"x"})",
     R"({id:"minecraft:stone"})"},
    {comp::kBees, R"([{entity_data:{id:bee},ticks_in_hive:1,min_ticks_in_hive:2},{entity_data:{},ticks_in_hive:1,min_ticks_in_hive:2},{entity_data:{id:bee},ticks_in_hive:"x",min_ticks_in_hive:2}])",
     R"([{ticks_in_hive:1,entity_data:{id:"minecraft:bee"},min_ticks_in_hive:2}])"},
    {comp::kRecipes, R"(["a",5,"No!"])",
     R"(["minecraft:a"])"},
    {comp::kRecipes, R"(5)",
     R"()"},
    {comp::kContainerLoot, R"({loot_table:"a",seed:"x"})",
     R"({loot_table:"minecraft:a"})"},
    {comp::kContainerLoot, R"({seed:1})",
     R"()"},
    {comp::kLodestoneTracker, R"({target:{dimension:overworld,pos:[1,2]},tracked:0b})",
     R"({tracked:0b})"},
    {comp::kLodestoneTracker, R"({target:{dimension:overworld,pos:[1,2,3,4]},tracked:"x"})",
     R"({target:{pos:[I;1,2,3],dimension:"minecraft:overworld"}})"},
    {comp::kCanBreak, R"([{blocks:stone,state:{a:"b",c:5,d:{min:5,max:"1"}}},{blocks:nope},5])",
     R"([{blocks:"minecraft:stone",state:{a:"b",d:{max:"1"}}},{}])"},
    {comp::kCanBreak, R"([5])",
     R"()"},
    {comp::kCanBreak, R"({blocks:nope,state:5,components:{damage:-1,rarity:"epic"}})",
     R"({components:{"minecraft:rarity":"epic"}})"},
    {comp::kLock, R"({items:nope,count:{min:5,max:1}})",
     R"({})"},
    {comp::kLock, R"({items:[stone,nope],count:{min:"x",max:3},components:{damage:-1,rarity:"epic"}})",
     R"({components:{"minecraft:rarity":"epic"},count:{max:3},items:"minecraft:stone"})"},
    {comp::kLock, R"({components:5,count:"x"})",
     R"({})"},
    {comp::kDispenseBehavior, R"([{type:spawn_tnt},{type:nope},{type:shoot_projectile,offset:[1,2,3,4],scale:1,uncertainty:1,power:1,sound:5},{type:shoot_projectile,offset:[1,2],scale:1,uncertainty:1,power:1},{type:shoot_projectile,offset:[1,2,3],scale:1,uncertainty:200,power:1}])",
     R"([{type:"minecraft:spawn_tnt"},{offset:[1.0d,2.0d,3.0d],scale:1.0d,power:1.0f,uncertainty:1.0f,type:"minecraft:shoot_projectile"}])"},
    {comp::kDispenseBehavior, R"(5)",
     R"()"},
    {comp::kCompostable, R"({layers:5b})",
     R"({layers:5})", true},
    {comp::kCompostable, R"({layers:{}})",
     R"()"},
    {comp::kCookingFuel, R"({burn_time:5})",
     R"()"},
    {comp::kProvidesBannerPatterns, R"([globe,nope])",
     R"("minecraft:globe")"},
    {comp::kProvidesBannerPatterns, R"("#nope")",
     R"()"},
    {comp::kDamage, R"(-1)",
     R"()"},
    {comp::kMaxStackSize, R"(100)",
     R"()"},
    {comp::kRarity, R"(nope)",
     R"()"},
    {comp::kItemModel, R"("No!")",
     R"()"},
};
// clang-format on

TEST(KeptTags, WhatIsWrongTakesNothingElseWithIt) {
    const u32 held = item::patches().live();
    for (const Row& row : kRows) {
        const std::string name(item::component_name(row.type)),
            tag = "{id:stone,components:{\"" + name + "\":" + row.said + ",repair_cost:7}}";
        for (const bool partial : {true, false}) {
            ItemStack s;
            const Verdict v = with_tag(tag, [&](nbt::Tag t) { return item::stack_from_nbt(t, s, partial); });
            if (!partial && !row.right) {
                EXPECT_EQ(v, Verdict::kMalformed) << tag;
                continue;
            }
            ASSERT_EQ(v, Verdict::kOk) << tag;
            base::ByteBuf back;
            nbt::Writer w(back);
            w.root(nbt::kCompound);
            item::patch_to_nbt(s.patch(), w);
            w.end_compound();
            nbt::Doc has;
            ASSERT_EQ(has.parse({back.data, back.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
            std::string text;
            nbt::print_snbt(has.root(), text);
            const nbt::Tag its = has.root().get(name);
            EXPECT_EQ(has.root().get("minecraft:repair_cost").as_int(), 7) << tag << " -> " << text;
            EXPECT_EQ(static_cast<bool>(its), row.left[0] != 0) << tag << " -> " << text;
            if (its && row.left[0])
                EXPECT_TRUE(with_tag(row.left, [&](nbt::Tag want) { return nbt::equal(want, its); })) << tag << " -> " << text;
        }
    }
    EXPECT_EQ(item::patches().live(), held);
}

// A list with an end keeps the first of what is right, and what is behind them is not looked at.
TEST(KeptTags, OfTooManyTheFirstAreKept) {
    const auto lines = [](u32 n, const char* first) {
        std::string tag = std::string("[") + first;
        for (u32 i = 0; i < n; ++i) tag += ",a";
        return tag + "]";
    };
    const auto read = [](const std::string& tag, bool partial, u32& n) {
        base::ByteBuf wire;
        const Verdict v = with_tag(tag, [&](nbt::Tag t) { return item::value_from_nbt(comp::kLore, t, wire, partial); });
        proto::Reader in(std::span<const u8>{wire.data, wire.len});
        n = v == Verdict::kOk ? in.varint() : 0;
        return v;
    };
    u32 n;
    EXPECT_EQ(read(lines(255, "b"), false, n), Verdict::kOk);
    EXPECT_EQ(n, 256u);
    EXPECT_EQ(read(lines(256, "b"), false, n), Verdict::kMalformed);
    EXPECT_EQ(read(lines(300, "b"), true, n), Verdict::kOk);
    EXPECT_EQ(n, 256u);
    EXPECT_EQ(read(lines(256, "5"), true, n), Verdict::kOk);
    EXPECT_EQ(n, 256u) << "one that is none takes nobody's place";
}

// The bytes that a file of ours has of a component are read so too: what a pack that has gone brought is wrong in them.
TEST(KeptTags, AFileIsReadInPartAsATagIs) {
    const auto text = [](std::string_view snbt) {
        base::ByteBuf tag;
        nbt::SnbtError why;
        EXPECT_TRUE(nbt::read_snbt_fully(snbt, tag, why)) << snbt;
        return Bytes(tag.data, tag.data + tag.len);
    };
    const auto left = [](u32 type, const Bytes& value) -> std::string {
        base::ByteBuf strict, partly, back;
        EXPECT_EQ(item::check_value(type, value, strict), Verdict::kMalformed) << "a client's";
        if (item::value_from_file(type, value, partly, nullptr) != Verdict::kOk) return "nothing";
        nbt::Writer w(back);
        w.root(nbt::kCompound);
        item::value_to_nbt(type, {partly.data, partly.len}, w, "v");
        w.end_compound();
        nbt::Doc doc;
        EXPECT_EQ(doc.parse({back.data, back.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        std::string out;
        nbt::print_snbt(doc.root().get("v"), out);
        return out;
    };
    const Bytes one = text("one"), none = text("[]"), click = text("{text:b,click_event:{action:show_dialog,dialog:\"x:gone\"}}");
    EXPECT_EQ(left(comp::kLore, vi(3) + one + click + none), "[\"one\",\"b\"]");
    EXPECT_EQ(left(comp::kCustomName, click), "\"b\"");
    EXPECT_EQ(left(comp::kCustomName, none), "nothing");
    const Bytes no{0}, yes{1};
    EXPECT_EQ(left(comp::kWrittenBookContent,
                   str("t") + no + str("a") + vi(0) + vi(4) + one + no + none + no + click + no + one + yes + none + no),
              "{author:\"a\",pages:[{raw:\"one\"},{raw:\"b\"},{raw:\"one\"}],title:{raw:\"t\"}}");
    const auto modifier = [&](const char* id, const Bytes& shown) {
        return vi(0) + str(id) + Bytes(8) + vi(0) + vi(0) + vi(2) + shown;
    };
    const std::string modifiers = left(comp::kAttributeModifiers, vi(2) + modifier("x:a", none) + modifier("x:b", click));
    EXPECT_NE(modifiers.find("id:\"x:a\""), std::string::npos) << modifiers;
    EXPECT_NE(modifiers.find("{type:\"override\",value:\"b\"}"), std::string::npos) << modifiers;
    const Bytes black = vi(15) + no, lines = one + one + one + click, plain = one + one + one + one;
    EXPECT_EQ(left(comp::kSignTextFront, lines + no + black),
              "{color:\"black\",has_glowing_text:0b,messages:[\"one\",\"one\",\"one\",\"b\"]}");
    EXPECT_EQ(left(comp::kSignTextFront, one + one + one + none + no + black), "nothing") << "three are no four";
    EXPECT_EQ(left(comp::kSignTextFront, plain + yes + lines + black),
              "{color:\"black\",has_glowing_text:0b,messages:[\"one\",\"one\",\"one\",\"one\"]}")
        << "lenientOptionalFieldOf";
}

}  // namespace
