// SPDX-License-Identifier: GPL-3.0-or-later
// Tags of older versions, brought up step by step (nbt/upgrade). Each step has a tag as the version before it wrote it and what
// the data fix of the jar makes of it, both written by hand; whether vanilla agrees is asked by
// tools/vanilla/record_steps/upgrade.py.
//
// `state_of`, `block_entity_of`, `item_of` and `entity_of` run the chain from a version to now, so what later steps do is in the
// "after" as well; `step` runs one alone. What is compared is compounds as maps, printed.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "nbt/snbt.hpp"
#include "nbt/upgrade/json.hpp"
#include "nbt/upgrade/steps.hpp"
#include "nbt/upgrade/upgrade.hpp"
#include "nbt/upgrade/uri.hpp"

namespace {

using namespace nbt::upgrade;
using nbt::Tree;

Tree tree(std::string_view snbt) {
    base::ByteBuf bytes;
    nbt::SnbtError err;
    nbt::Doc doc;
    usize weighs = 0;
    if (!nbt::read_snbt_fully(snbt, bytes, err)) {
        ADD_FAILURE() << "no tag: " << snbt << " (" << err.key << " at " << err.cursor << ")";
        return {};
    }
    EXPECT_EQ(doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    return Tree(doc.root(), weighs);
}

std::string shown(const Tree& t) {
    if (!t) return "(gone)";
    base::ByteBuf bytes;
    nbt::Writer(bytes).root(t.type());
    t.write(bytes);
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    std::string s;
    nbt::print_snbt(doc.root(), s);
    return s;
}
std::string shown(std::string_view snbt) { return shown(tree(snbt)); }

// The chain as it is called; and once more with no step left out for what is not there (Work::every): `only` as the filter has
// it, and `holds`, are for speed, and every case here holds them to it.
std::string after(bool (*fn)(Tree&, i32, Said&), Ref ref, std::string_view snbt, i32 from) {
    Tree t = tree(snbt), all = tree(snbt);
    Said said;
    EXPECT_TRUE(fn(t, from, said));
    Work every{u64{1} << 40, true};
    const bool known = ref != Ref::kEntity && ref != Ref::kBlockEntity;
    const Tree* const id = get(t, "id");
    if (t && (known || (is_text(id) && said.lines().empty()))) {
        EXPECT_TRUE(bring_up(ref, all, from, said, every));
        EXPECT_EQ(shown(all), shown(t)) << "a step was left out that had something to do: " << snbt << " from " << from;
    }
    return shown(t);
}
std::string state_of(std::string_view snbt, i32 from) { return after(block_state, Ref::kBlockState, snbt, from); }
std::string block_entity_of(std::string_view snbt, i32 from) { return after(block_entity, Ref::kBlockEntity, snbt, from); }
std::string item_of(std::string_view snbt, i32 from) { return after(item, Ref::kItem, snbt, from); }
std::string entity_of(std::string_view snbt, i32 from) { return after(entity, Ref::kEntity, snbt, from); }

// The step of that fix and version alone, on a tag of its type.
std::string step(const char* fix, i32 version, std::string_view snbt, i32 sub = 0) {
    Tree t = tree(snbt);
    Said said;
    bool found = false;
    for (const Step& s : steps())
        if (s.key == key_of(version, sub) && std::string_view(s.fix) == fix) {
            const bool is_text = t.type() == nbt::kString;
            const bool names = s.ref == Ref::kBlockName || s.ref == Ref::kItemName || s.ref == Ref::kFlatState ||
                               s.ref == Ref::kText || s.ref == Ref::kParticle;
            if (is_text != names && s.ref != Ref::kText) continue;
            found = true;
            s.run(t, s, said);
        }
    EXPECT_TRUE(found) << fix << " " << version;
    return shown(t);
}

// ------------------------------------------------------------------------------------------- block states

TEST(Upgrade, ABlockIsCalledWhatItIsCalledNow) {
    EXPECT_EQ(state_of(R"({Name:"minecraft:grass"})", 3691), shown(R"({id:"minecraft:short_grass"})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:grass"})", 3692),
              shown(R"({id:"minecraft:grass"})"));  // (of a version that has it no more)
    EXPECT_EQ(state_of(R"({Name:"minecraft:grass_path"})", 2679), shown(R"({id:"minecraft:dirt_path"})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:chain",Properties:{axis:"x"}})", 4540),
              shown(R"({id:"minecraft:iron_chain",properties:{axis:"x"}})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:bee_hive"})", 2208), shown(R"({id:"minecraft:beehive"})"));
    EXPECT_EQ(state_of(R"({Name:"other:grass"})", 1952), shown(R"({id:"other:grass"})"));
    // createRenamer looks a name up with its namespace, and leaves one that it does not know as it was written.
    EXPECT_EQ(state_of(R"({Name:"grass"})", 1952), shown(R"({id:"minecraft:short_grass"})"));
    EXPECT_EQ(state_of(R"({Name:"stone"})", 1952), shown(R"({id:"stone"})"));
}

TEST(Upgrade, CopperWasRenamedTwice) {
    EXPECT_EQ(state_of(R"({Name:"minecraft:semi_weathered_copper_block"})", 2689), shown(R"({id:"minecraft:weathered_copper"})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:weathered_copper_block"})", 2689), shown(R"({id:"minecraft:oxidized_copper"})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:weathered_copper_block"})", 2690), shown(R"({id:"minecraft:weathered_copper"})"));
}

TEST(Upgrade, AWallsSidesAreLowOrNone) {
    EXPECT_EQ(
        state_of(R"({Name:"minecraft:brick_wall",Properties:{east:"true",west:"false",north:"true",south:"false",up:"true"}})",
                 2502),
        shown(R"({id:"minecraft:brick_wall",properties:{east:"low",west:"none",north:"low",south:"none",up:"true"}})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:brick_wall",Properties:{east:"tall"}})", 2503),
              shown(R"({id:"minecraft:brick_wall",properties:{east:"tall"}})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:oak_fence",Properties:{east:"true"}})", 2502),
              shown(R"({id:"minecraft:oak_fence",properties:{east:"true"}})"));
}

TEST(Upgrade, AWireThatWasADotIsACross) {
    const auto wire = [](sv east, sv west, sv north, sv south, sv name, sv properties) {
        return std::string("{")
            .append(name)
            .append(":\"minecraft:redstone_wire\",")
            .append(properties)
            .append(":{east:\"")
            .append(east)
            .append("\",west:\"")
            .append(west)
            .append("\",north:\"")
            .append(north)
            .append("\",south:\"")
            .append(south)
            .append("\"}}");
    };
    const auto was = [&](sv e, sv w, sv n, sv s) { return state_of(wire(e, w, n, s, "Name", "Properties"), 2530); };
    const auto is = [&](sv e, sv w, sv n, sv s) { return shown(wire(e, w, n, s, "id", "properties")); };
    EXPECT_EQ(was("none", "none", "none", "none"), is("side", "side", "side", "side"));
    EXPECT_EQ(was("none", "none", "side", "none"), is("none", "none", "side", "side"));
    EXPECT_EQ(was("up", "none", "none", "none"), is("up", "side", "none", "none"));
    EXPECT_EQ(was("side", "none", "up", "none"), is("side", "none", "up", "none"));
}

TEST(Upgrade, ACauldronWithWaterIsAnotherBlock) {
    EXPECT_EQ(state_of(R"({Name:"minecraft:cauldron",Properties:{level:"0"}})", 2678), shown(R"({id:"minecraft:cauldron"})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:cauldron"})", 2678), shown(R"({id:"minecraft:cauldron"})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:cauldron",Properties:{level:"3"}})", 2678),
              shown(R"({id:"minecraft:water_cauldron",properties:{level:"3"}})"));
}

TEST(Upgrade, PropertiesThatWereRenamed) {
    EXPECT_EQ(state_of(R"({Name:"minecraft:jigsaw",Properties:{facing:"down"}})", 2517),
              shown(R"({id:"minecraft:jigsaw",properties:{orientation:"down_south"}})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:jigsaw",Properties:{}})", 2517),
              shown(R"({id:"minecraft:jigsaw",properties:{orientation:"north_up"}})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:creaking_heart",Properties:{active:"true"}})", 4293),
              shown(R"({id:"minecraft:creaking_heart",properties:{creaking_heart_state:"awake"}})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:creaking_heart",Properties:{active:"false"}})", 4293),
              shown(R"({id:"minecraft:creaking_heart",properties:{creaking_heart_state:"uprooted"}})"));
    EXPECT_EQ(state_of(R"({Name:"minecraft:test_block",Properties:{test_block_mode:"log"}})", 4304),
              shown(R"({id:"minecraft:test_block",properties:{mode:"log"}})"));
}

TEST(Upgrade, AFlatStateKeepsWhatIsBehindItsName) {
    EXPECT_EQ(step("LegacyBlockRenameFix", 3692, R"("minecraft:grass")"), shown(R"("minecraft:short_grass")"));
    EXPECT_EQ(block_entity_of(R"({id:"jigsaw",final_state:"minecraft:grimstone_stairs[facing=east]{a:1}"})", 2695),
              shown(R"({id:"minecraft:jigsaw",final_state:"minecraft:cobbled_deepslate_stairs[facing=east]{a:1}"})"));
}

// ------------------------------------------------------------------------------------------- block entities

TEST(Upgrade, AJigsawsOldNames) {
    EXPECT_EQ(
        block_entity_of(R"({id:"minecraft:jigsaw",attachement_type:"a:b",target_pool:"c:d",final_state:"minecraft:air"})", 2517),
        shown(R"({id:"minecraft:jigsaw",name:"a:b",target:"a:b",pool:"c:d",final_state:"minecraft:air"})"));
}

TEST(Upgrade, ASignHasTwoSides) {
    const std::string empty = R"({"text":""})";
    EXPECT_EQ(
        block_entity_of(
            R"({id:"minecraft:sign",Text1:'{"text":"a"}',Text2:'"b"',Color:"red",GlowingText:1b,FilteredText1:'{"text":"*"}'})",
            3438),
        shown(
            R"({id:"minecraft:sign",is_waxed:0b,allow_op_features:1b,front_text:{messages:[{text:"a"},"b",{text:""},{text:""}],color:"red",has_glowing_text:1b,
                    filtered_messages:[{text:"*"},"b",{text:""},{text:""}]},back_text:{messages:[{text:""},{text:""},{text:""},{text:""}],color:"black",has_glowing_text:0b}})"));
    // FilteredSignsFix: what 1.18 had filtered is dropped before.
    EXPECT_NE(
        block_entity_of(R"({id:"minecraft:sign",Text1:'{"text":"a"}',FilteredText1:'{"text":"*"}'})", 3096).find("messages"),
        std::string::npos);
    EXPECT_EQ(
        block_entity_of(R"({id:"minecraft:sign",Text1:'{"text":"a"}',FilteredText1:'{"text":"*"}'})", 3096).find("filtered"),
        std::string::npos);
}

TEST(Upgrade, ASignOfASnapshotLosesWhatIsWrongInIt) {
    // DropInvalidSignDataFix: filtered lines that are empty are the lines themselves, and none if all of them are.
    EXPECT_EQ(
        step(
            "DropInvalidSignDataFix", 3564,
            R"({id:"minecraft:sign",Text1:"x",Color:"red",front_text:{messages:['{"text":"a"}','{"text":"b"}'],filtered_messages:['{"text":""}','{"text":"*"}']},
                       back_text:{messages:['{"text":"a"}'],filtered_messages:['{"text":""}']}})"),
        shown(
            R"({id:"minecraft:sign",front_text:{messages:['{"text":"a"}','{"text":"b"}'],filtered_messages:['{"text":"a"}','{"text":"*"}']},back_text:{messages:['{"text":"a"}']}})"));
}

TEST(Upgrade, ABannersPatterns) {
    EXPECT_EQ(
        block_entity_of(R"({id:"minecraft:banner",Patterns:[{Pattern:"flo",Color:14},{Pattern:"other",Color:77},{}]})", 3817),
        shown(
            R"({id:"minecraft:banner",patterns:[{pattern:"minecraft:flower",color:"red"},{pattern:"other",color:"white"},{color:"white"}]})"));
}

TEST(Upgrade, AnOminousBannerKeepsItsName) {
    EXPECT_EQ(
        block_entity_of(R"({id:"minecraft:banner",CustomName:'{"color":"gold","translate":"block.minecraft.illager_banner"}'})",
                        1952),
        shown(
            R"({id:"minecraft:banner",components:{"minecraft:item_name":{translate:"block.minecraft.ominous_banner"},"minecraft:rarity":"uncommon"}})"));
    EXPECT_EQ(block_entity_of(R"({id:"minecraft:banner",CustomName:'{"text":"Mine"}'})", 1952),
              shown(R"({id:"minecraft:banner",CustomName:{text:"Mine"}})"));
}

TEST(Upgrade, AFurnaceRemembersItsRecipes) {
    EXPECT_EQ(
        block_entity_of(
            R"({id:"minecraft:furnace",BurnTime:5s,CookTime:6s,CookTimeTotal:7s,RecipesUsedSize:3,RecipeLocation0:"glass",RecipeAmount0:2,
                                  RecipeLocation1:"minecraft:stone",RecipeAmount1:0,RecipeLocation2:5,RecipeAmount2:1})",
            2500),
        shown(
            R"({id:"minecraft:furnace",lit_time_remaining:5s,lit_total_time:5s,cooking_time_spent:6s,cooking_total_time:7s,RecipesUsed:{"minecraft:glass":2}})"));
    // A count that no file has the entries of: the loop ends with the tag.
    EXPECT_EQ(step("FurnaceRecipeFix", 2501, R"({id:"minecraft:furnace",RecipesUsedSize:2147483647})"),
              shown(R"({id:"minecraft:furnace",RecipesUsed:{}})"));
}

TEST(Upgrade, ASkullsOwner) {
    EXPECT_EQ(
        block_entity_of(
            R"({id:"minecraft:skull",Owner:{Id:"00000001-0002-0003-0004-000000000005",Name:"abc",Properties:{textures:[{Value:"v",Signature:"s"},{Value:"w"}]}}})",
            2513),
        shown(
            R"({id:"minecraft:skull",profile:{id:[I;1,131075,262144,5],name:"abc",properties:[{name:"textures",value:"v",signature:"s"},{name:"textures",value:"w"}]}})"));
    EXPECT_EQ(block_entity_of(R"({id:"minecraft:skull",ExtraType:"a name that is too long"})", 3465),
              shown(R"({id:"minecraft:skull",profile:{}})"));
    EXPECT_EQ(block_entity_of(R"({id:"minecraft:skull"})", 3465), shown(R"({id:"minecraft:skull"})"));
}

TEST(Upgrade, ASpawnersEntities) {
    EXPECT_EQ(
        block_entity_of(
            R"({id:"minecraft:mob_spawner",SpawnData:{id:"minecraft:pig"},SpawnPotentials:[{Entity:{id:"cow"},Weight:3,more:1},{Entity:{id:"minecraft:pig"}}]})",
            2730),
        shown(R"({id:"minecraft:mob_spawner",SpawnData:{entity:{id:"minecraft:pig"}},
                        SpawnPotentials:[{data:{entity:{id:"minecraft:cow"},more:1},weight:3},{data:{entity:{id:"minecraft:pig"}},weight:1}]})"));
    // One that its version does not have, and the list is no list of entities (ListCodec): it stays as it is.
    const char* const other =
        R"({id:"minecraft:mob_spawner",SpawnData:{},SpawnPotentials:[{Entity:{id:"minecraft:cow"},Weight:3},{Entity:{id:"a:b"},Weight:3}]})";
    EXPECT_EQ(block_entity_of(other, 2730), shown(other));
}

TEST(Upgrade, WhatATrialSpawnerWas) {
    EXPECT_EQ(block_entity_of(R"({id:"minecraft:trial_spawner",total_mobs:3f,spawn_range:4,other:1})", 3824),
              shown(R"({id:"minecraft:trial_spawner",normal_config:{total_mobs:3f,spawn_range:4},other:1})"));
    const std::string normal =
        R"({simultaneous_mobs:1.0f,simultaneous_mobs_added_per_player:0.5f,spawn_potentials:[{data:{entity:{id:"minecraft:breeze"}},weight:1}],ticks_between_spawn:20,
                                   total_mobs:2.0f,total_mobs_added_per_player:1.0f})";
    const std::string eject =
        R"(loot_tables_to_eject:[{data:"minecraft:spawners/ominous/trial_chamber/key",weight:3},{data:"minecraft:spawners/ominous/trial_chamber/consumables",weight:7}])";
    const std::string named = shown(
        R"({id:"minecraft:trial_spawner",normal_config:"minecraft:trial_chamber/breeze/normal",ominous_config:"minecraft:trial_chamber/breeze/ominous"})");
    const auto of = [&](const std::string& ominous) {
        return block_entity_of("{id:\"minecraft:trial_spawner\",normal_config:" + normal + ",ominous_config:" + ominous + "}",
                               4060);
    };
    EXPECT_EQ(of("{" + eject + ",simultaneous_mobs:2.0f,total_mobs:4.0f}"), named);
    // ...laid over the other, whole and without what is the default (removeDefaults: two at a time)
    const std::string rest =
        R"(,simultaneous_mobs_added_per_player:0.5f,spawn_potentials:[{data:{entity:{id:"minecraft:breeze"}},weight:1}],ticks_between_spawn:20,total_mobs_added_per_player:1.0f)";
    EXPECT_EQ(of("{" + eject + ",simultaneous_mobs:2.0f,total_mobs:4.0f" + rest + "}"), named);
    EXPECT_EQ(of("{" + eject + ",total_mobs:4.0f" + rest + "}"), named);
    EXPECT_NE(of("{" + eject + ",total_mobs:5.0f" + rest + "}"), named);
}

TEST(Upgrade, LocksAndWhatIsNone) {
    EXPECT_EQ(block_entity_of(R"({id:"minecraft:chest",Lock:'a"b'})", 4067),
              shown(R"({id:"minecraft:chest",lock:{components:{"minecraft:custom_name":'"a\\"b"'}}})"));
    EXPECT_EQ(block_entity_of(R"({id:"minecraft:chest",Lock:""})", 4067), shown(R"({id:"minecraft:chest"})"));
    EXPECT_EQ(block_entity_of(R"({id:"minecraft:chest",lock:{components:{"minecraft:custom_name":'""'}}})", 4175),
              shown(R"({id:"minecraft:chest"})"));
}

TEST(Upgrade, ABedHasNoBlockEntity) {
    EXPECT_EQ(block_entity_of(R"({id:"minecraft:bed"})", 4884), "(gone)");
    EXPECT_EQ(block_entity_of(R"({id:"minecraft:bed"})", 1952), "(gone)");
    EXPECT_EQ(entity_of(R"({id:"minecraft:falling_block",TileEntityData:{id:"minecraft:bed"}})", 4884),
              shown(R"({id:"minecraft:falling_block"})"));
}

TEST(Upgrade, APotsFourSides) {
    EXPECT_EQ(
        block_entity_of(R"({id:"minecraft:decorated_pot",shards:["minecraft:pottery_shard_archer","minecraft:brick"]})", 3437),
        shown(
            R"({id:"minecraft:decorated_pot",sherds:{back:{id:"minecraft:archer_pottery_sherd"},left:{id:"minecraft:brick"},right:{id:"minecraft:brick"},front:{id:"minecraft:brick"}}})"));
}

TEST(Upgrade, AHivesBees) {
    EXPECT_EQ(
        block_entity_of(
            R"({id:"minecraft:beehive",FlowerPos:{X:1,Y:2,Z:3},Bees:[{MinOccupationTicks:4,TicksInHive:5,EntityData:{id:"minecraft:bee",HivePos:{X:6,Y:7,Z:8}}}]})",
            3465),
        shown(
            R"({id:"minecraft:beehive",flower_pos:[I;1,2,3],bees:[{min_ticks_in_hive:4,ticks_in_hive:5,entity_data:{id:"minecraft:bee",hive_pos:[I;6,7,8]}}]})"));
}

// ------------------------------------------------------------------------------------------- items

TEST(Upgrade, AStacksTagIsComponents) {
    EXPECT_EQ(
        item_of(R"({Slot:3b,id:"stick",Count:5b,tag:{Damage:0,RepairCost:2,mine:1}})", 3465),
        shown(
            R"({Slot:3b,id:"minecraft:stick",count:5,components:{"minecraft:repair_cost":2,"minecraft:custom_data":{mine:1}}})"));
    EXPECT_EQ(item_of(R"({id:"minecraft:stick",Count:5b})", 3465), shown(R"({id:"minecraft:stick",count:5})"));
    // ItemStackData.read: no count, no stack
    EXPECT_EQ(item_of(R"({id:"minecraft:stick",tag:{Damage:1}})", 3465), shown(R"({id:"minecraft:stick",tag:{Damage:1}})"));
    EXPECT_EQ(item_of("{}", 3465), "{}");
    // (moveTagToComponent's default is an int: a nought of another type is none.)
    EXPECT_EQ(item_of(R"({id:"minecraft:stick",Count:1b,tag:{Damage:0s}})", 3465),
              shown(R"({id:"minecraft:stick",count:1,components:{"minecraft:damage":0s}})"));
}

TEST(Upgrade, WhatAStackHidIsOneComponent) {
    EXPECT_EQ(
        item_of(R"({id:"minecraft:stick",Count:1b,tag:{Unbreakable:1b,HideFlags:5,Enchantments:[{id:"sharpness",lvl:3s}]}})",
                3465),
        shown(R"({id:"minecraft:stick",count:1,components:{"minecraft:unbreakable":{},"minecraft:enchantments":{sharpness:3},
                        "minecraft:tooltip_display":{hide_tooltip:0b,hidden_components:["minecraft:enchantments","minecraft:unbreakable"]}}})"));
}

TEST(Upgrade, EnchantmentsThatAreNoneShineAllTheSame) {
    EXPECT_EQ(item_of(R"({id:"minecraft:stick",Count:1b,tag:{Enchantments:[{id:"minecraft:mending",lvl:0s},{}]}})", 3465),
              shown(R"({id:"minecraft:stick",count:1,components:{"minecraft:enchantment_glint_override":1b}})"));
    EXPECT_EQ(item_of(R"({id:"minecraft:stick",Count:1b,tag:{Enchantments:[{id:"sweeping",lvl:999}]}})", 3802),
              shown(R"({id:"minecraft:stick",count:1,components:{"minecraft:enchantments":{"minecraft:sweeping_edge":255}}})"));
}

TEST(Upgrade, ANameThatIsNoJsonIsDropped) {
    EXPECT_EQ(
        item_of(
            R"({id:"minecraft:stick",Count:1b,tag:{display:{Name:'{"text":"a"}',Lore:['"x"','bare','{"text":"y",}'],color:5,own:1}}})",
            3465),
        shown(
            R"({id:"minecraft:stick",count:1,components:{"minecraft:custom_name":{text:"a"},"minecraft:lore":["x"],"minecraft:dyed_color":5,"minecraft:custom_data":{display:{own:1}}}})"));
}

TEST(Upgrade, WhatLiesInABoxInABox) {
    EXPECT_EQ(
        item_of(
            R"({id:"minecraft:shulker_box",Count:1b,tag:{BlockEntityTag:{Items:[{Slot:-1b,id:"minecraft:shulker_box",Count:1b,tag:{BlockEntityTag:{id:"x",
                          Items:[{Slot:0b,id:"minecraft:grass",Count:2b}]}}}],Other:1}}})",
            3465),
        shown(
            R"({id:"minecraft:shulker_box",count:1,components:{"minecraft:block_entity_data":{id:"minecraft:shulker_box",Other:1},"minecraft:container":[{slot:255,item:{id:"minecraft:shulker_box",count:1,
                        components:{"minecraft:container":[{slot:0,item:{id:"minecraft:short_grass",count:2}}]}}}]}})"));
}

TEST(Upgrade, APotion) {
    EXPECT_EQ(
        item_of(
            R"({id:"minecraft:potion",Count:1b,tag:{Potion:"minecraft:empty",CustomPotionColor:5,CustomPotionEffects:[{Id:33b,Duration:9,HiddenEffect:{Id:1b}},{Id:77b}]}})",
            3465),
        shown(
            R"({id:"minecraft:potion",count:1,components:{"minecraft:potion_contents":{custom_color:5,custom_effects:[{id:"minecraft:darkness",duration:9,hidden_effect:{id:"minecraft:speed"}},{}]}}})"));
}

TEST(Upgrade, ModifiersAreCalledByOneName) {
    EXPECT_EQ(
        item_of(R"({id:"minecraft:stick",Count:1b,tag:{AttributeModifiers:[
                {AttributeName:"generic.maxHealth",Name:"Random spawn bonus",Amount:1d,Operation:2,UUIDMost:1L,UUIDLeast:2L},{AttributeName:"generic.maxHealth",Name:"Random spawn bonus",Amount:2d,UUID:[I;0,0,0,9]},
                {AttributeName:"a:b",Name:"x",Slot:"head",UUIDMost:4294967298L,UUIDLeast:12884901892L}]}})",
                2513),
        shown(
            R"({id:"minecraft:stick",count:1,components:{"minecraft:attribute_modifiers":[{id:"minecraft:random_spawn_bonus",type:"minecraft:max_health",amount:3d,operation:"add_multiplied_total"},
                        {id:"minecraft:00000001-0000-0002-0000-000300000004",type:"a:b",amount:0d,operation:"add_value",slot:"head"}]}})"));
}

TEST(Upgrade, WhatABlockPredicateSaid) {
    EXPECT_EQ(
        step(
            "ItemStackComponentizationFix", 3818,
            R"({id:"minecraft:stick",Count:1b,tag:{CanPlaceOn:["minecraft:chest[facing=north, type = single,x]{a:1}","#a:b","]["]}})",
            5),
        shown(
            R"({id:"minecraft:stick",count:1,components:{"minecraft:can_place_on":{predicates:[{blocks:"minecraft:chest",state:{facing:"north",type:"single"},nbt:"{a:1}"},{blocks:"#a:b"},{blocks:"]"}]}}})"));
}

TEST(Upgrade, BooksRocketsAndMaps) {
    EXPECT_EQ(
        item_of(
            R"({id:"minecraft:written_book",Count:1b,tag:{title:"T",author:"A",pages:['{"text":"p"}'],filtered_pages:{"0":'{"text":"q"}'}}})",
            3465),
        shown(
            R"({id:"minecraft:written_book",count:1,components:{"minecraft:written_book_content":{title:{raw:"T"},author:"A",pages:[{raw:{text:"p"},filtered:{text:"q"}}]}}})"));
    EXPECT_EQ(
        item_of(
            R"({id:"minecraft:firework_rocket",Count:1b,tag:{Fireworks:{Flight:3b,Explosions:[{Type:4b,Trail:1b},{Type:-1b}]}}})",
            3465),
        shown(
            R"({id:"minecraft:firework_rocket",count:1,components:{"minecraft:fireworks":{flight_duration:3b,explosions:[{shape:"burst",has_trail:1b},{shape:"small_ball"}]}}})"));
    EXPECT_EQ(
        item_of(
            R"({id:"minecraft:filled_map",Count:1b,tag:{map:7,display:{Name:'{"translate":"filled_map.monument"}',MapColor:3},Decorations:[{id:"+",type:9b,x:1d,z:2d,rot:180d}]}})",
            3465),
        shown(
            R"({id:"minecraft:ocean_monument_map",count:1,components:{"minecraft:map_id":7,"minecraft:map_decorations":{"+":{type:"monument",x:1d,z:2d,rotation:180f}}}})"));
}

TEST(Upgrade, ComponentsThatChanged) {
    EXPECT_EQ(
        item_of(
            R"({id:"minecraft:stick",count:1,components:{"minecraft:food":{nutrition:1,eat_seconds:2f,effects:[{effect:{id:"a:b"},probability:0.5f}]},"minecraft:fire_resistant":{},"minecraft:lock":""}})",
            4058),
        shown(
            R"({id:"minecraft:stick",count:1,components:{"minecraft:food":{nutrition:1},"minecraft:consumable":{consume_seconds:2f,sound:"minecraft:entity.generic.eat",on_consume_effects:[{type:"minecraft:apply_effects",effects:[{id:"a:b"}],probability:0.5f}]},
                        "minecraft:damage_resistant":{types:"#minecraft:is_fire"}}})"));
    EXPECT_EQ(
        item_of(
            R"({id:"minecraft:stick",count:1,components:{"minecraft:custom_model_data":7,"minecraft:equippable":{slot:"head",model:"a:b"}}})",
            4174),
        shown(
            R"({id:"minecraft:stick",count:1,components:{"minecraft:custom_model_data":{floats:[7f]},"minecraft:equippable":{slot:"head",asset_id:"a:b",equip_sound:"minecraft:item.armor.equip_generic",shearing_sound:"minecraft:item.shears.snip"}}})"));
    EXPECT_EQ(
        item_of(R"({id:"minecraft:axolotl_bucket",count:1,components:{"minecraft:bucket_entity_data":{Variant:4,Age:1}}})", 4298),
        shown(
            R"({id:"minecraft:axolotl_bucket",count:1,components:{"minecraft:bucket_entity_data":{Age:1},"minecraft:axolotl/variant":"blue"}})"));
    EXPECT_EQ(
        item_of(
            R"({id:"minecraft:tropical_fish_bucket",count:1,components:{"minecraft:bucket_entity_data":{BucketVariantTag:117506305}}})",
            4298),
        shown(
            R"({id:"minecraft:tropical_fish_bucket",count:1,components:{"minecraft:bucket_entity_data":{},"minecraft:tropical_fish/pattern":"stripey","minecraft:tropical_fish/base_color":"orange",
                        "minecraft:tropical_fish/pattern_color":"gray"}})"));
    EXPECT_EQ(
        item_of(
            R"({id:"minecraft:stick",count:1,components:{"minecraft:swing_animation":{type:"stab"},"minecraft:map_color":5,"minecraft:block_transformer":"a:b"}})",
            5006),
        shown(
            R"({id:"minecraft:stick",count:1,components:{"minecraft:attack_animation":{type:"stab"},"minecraft:interact_animation":{type:"stab"}}})"));
}

TEST(Upgrade, ASoundThatIsNotNamedWasTheDefault) {
    const auto of = [](sv components, i32 from) {
        return item_of(std::string(R"({id:"minecraft:stick",count:1,components:)").append(components).append("}"), from);
    };
    const auto is = [](sv components) {
        return shown(std::string(R"({id:"minecraft:stick",count:1,components:)").append(components).append("}"));
    };
    EXPECT_EQ(of(R"({"minecraft:consumable":{},"minecraft:equippable":{slot:"head",equip_sound:"a:b"}})", 5023),
              is(R"({"minecraft:consumable":{sound:"minecraft:entity.generic.eat"},
                     "minecraft:equippable":{slot:"head",equip_sound:"a:b",shearing_sound:"minecraft:item.shears.snip"}})"));
    EXPECT_EQ(of(R"({"minecraft:consumable":{sound:{sound_id:"a:b"}},"minecraft:equippable":{slot:"head",shearing_sound:"a:b"}})",
                 5124),
              is(R"({"minecraft:consumable":{sound:{sound_id:"a:b"}},
                     "minecraft:equippable":{slot:"head",equip_sound:"minecraft:item.armor.equip_generic",shearing_sound:"a:b"}})"));
    // From 5125 on none is none.
    EXPECT_EQ(of(R"({"minecraft:consumable":{},"minecraft:equippable":{slot:"head"}})", 5125),
              is(R"({"minecraft:consumable":{},"minecraft:equippable":{slot:"head"}})"));
    // What is no map stays what it is.
    EXPECT_EQ(of(R"({"minecraft:consumable":1,"minecraft:equippable":"x"})", 5023),
              is(R"({"minecraft:consumable":1,"minecraft:equippable":"x"})"));
}

TEST(Upgrade, AComponentsIdIsFollowedWhereverItStands) {
    const auto one = [](const char* fix, i32 version, sv components) { return step(fix, version, components); };
    // Taken off its item, and hidden in a tooltip: renamed with the component, and its value stays what the step makes of it.
    EXPECT_EQ(
        one("FireResistantToDamageResistantComponentFix", 4064,
            R"({"!minecraft:fire_resistant":{},"!lock":{},"minecraft:tooltip_display":{hidden_components:["fire_resistant","minecraft:lock",1b]},food:{}})"),
        shown(R"({"!minecraft:damage_resistant":{},"!minecraft:lock":{},
                        "minecraft:tooltip_display":{hidden_components:["minecraft:damage_resistant","minecraft:lock",1b]},food:{}})"));
    EXPECT_EQ(one("LodestoneCompassComponentFix", 3820, R"({"!lodestone_target":{}})"),
              shown(R"({"!minecraft:lodestone_tracker":{}})"));
    // One that becomes two, one that is gone; these two look at the ids of values as well.
    EXPECT_EQ(
        one("SwingAnimationComponentSplitFix", 5007,
            R"({swing_animation:{type:"stab"},food:{},"minecraft:tooltip_display":{hidden_components:["minecraft:swing_animation","a:b"]}})"),
        shown(R"({"minecraft:attack_animation":{type:"stab"},"minecraft:interact_animation":{type:"stab"},"minecraft:food":{},
                        "minecraft:tooltip_display":{hidden_components:["minecraft:attack_animation","minecraft:interact_animation","a:b"]}})"));
    EXPECT_EQ(one("SwingAnimationComponentSplitFix", 5007, R"({"!minecraft:swing_animation":{}})"),
              shown(R"({"!minecraft:attack_animation":{},"!minecraft:interact_animation":{}})"));
    EXPECT_EQ(
        one("RemoveDataComponentFix", 5008,
            R"({"!minecraft:map_color":{},"minecraft:map_color":5,"minecraft:tooltip_display":{hide_tooltip:1b,hidden_components:["map_color"]}})"),
        shown(R"({"minecraft:tooltip_display":{hide_tooltip:1b,hidden_components:[]}})"));
    // ...and through the chain, where the steps are asked first whether they are for it.
    EXPECT_EQ(
        item_of(R"({id:"minecraft:stick",count:1,components:{"!minecraft:swing_animation":{},"!map_color":{}}})", 5006),
        shown(
            R"({id:"minecraft:stick",count:1,components:{"!minecraft:attack_animation":{},"!minecraft:interact_animation":{}}})"));
    EXPECT_EQ(item_of(R"({id:"minecraft:stick",count:1,components:{lock:{}}})", 5006),
              shown(R"({id:"minecraft:stick",count:1,components:{"minecraft:lock":{}}})"));
}

TEST(Upgrade, WhatHasNoColonGetsItsNamespace) {
    EXPECT_EQ(namespaced("stone"), "minecraft:stone");
    EXPECT_EQ(namespaced(":stone"), "minecraft:stone");
    EXPECT_EQ(namespaced("Big Stone"), "minecraft:Big Stone");
    EXPECT_EQ(namespaced(""), "minecraft:");
    EXPECT_EQ(namespaced("DUMMY"), "DUMMY");
    EXPECT_EQ(namespaced("A:B:c"), "A:B:c");
    EXPECT_EQ(namespaced(":a:b"), "minecraft:a:b");
}

// ------------------------------------------------------------------------------------------- entities

TEST(Upgrade, WhoseSomethingIs) {
    EXPECT_EQ(
        entity_of(R"({id:"minecraft:wolf",UUIDMost:1L,UUIDLeast:2L,OwnerUUID:"0-0-0-0-7",Leash:{UUIDMost:3L,UUIDLeast:4L}})",
                  2513),
        shown(R"({id:"minecraft:wolf",UUID:[I;0,1,0,2],Owner:[I;0,0,0,7],leash:{UUID:[I;0,3,0,4]}})"));
    EXPECT_EQ(entity_of(R"({id:"minecraft:arrow",OwnerUUIDMost:1L,OwnerUUIDLeast:2L,pickup:1b})", 2510),
              shown(R"({id:"minecraft:arrow",Owner:[I;0,1,0,2],pickup:1b,item:{id:"minecraft:arrow",count:1}})"));
    EXPECT_EQ(entity_of(R"({id:"minecraft:snowball",owner:{M:0L,L:2L}})", 2510), shown(R"({id:"minecraft:snowball"})"));
    EXPECT_EQ(entity_of(R"({id:"minecraft:fox",TrustedUUIDs:[{M:1L,L:2L},{}]})", 2513),
              shown(R"({id:"minecraft:fox",Trusted:[[I;0,1,0,2],{}]})"));
}

TEST(Upgrade, WhatAMobWears) {
    EXPECT_EQ(
        entity_of(
            R"({id:"minecraft:zombie",ArmorItems:[{id:"minecraft:grass",Count:1b},{},{},{id:"minecraft:stone",Count:1b}],HandItems:[{},{id:"minecraft:stick",Count:1b}],
                            ArmorDropChances:[0.085f,1f,0.085f,2f],HandDropChances:[0f,0.085f]})",
            3465),
        shown(
            R"({id:"minecraft:zombie",equipment:{feet:{id:"minecraft:short_grass",count:1},head:{id:"minecraft:stone",count:1},offhand:{id:"minecraft:stick",count:1}},drop_chances:{legs:1f,head:2f,mainhand:0f}})"));
    EXPECT_EQ(
        entity_of(
            R"({id:"minecraft:horse",ArmorItem:{id:"minecraft:iron_horse_armor",Count:1b},SaddleItem:{id:"minecraft:saddle",Count:1b},ArmorItems:[{},{},{id:"minecraft:iron_horse_armor",Count:1b},{}]})",
            3465),
        shown(
            R"({id:"minecraft:horse",equipment:{body:{id:"minecraft:iron_horse_armor",count:1},saddle:{id:"minecraft:saddle",count:1}},drop_chances:{body:2f,saddle:2f}})"));
    EXPECT_EQ(entity_of(R"({id:"minecraft:pig",Saddle:1b})", 4299),
              shown(R"({id:"minecraft:pig",equipment:{saddle:{id:"minecraft:saddle",count:1}},drop_chances:{saddle:2f}})"));
    EXPECT_EQ(entity_of(R"({id:"minecraft:pig",Saddle:0b})", 4299), shown(R"({id:"minecraft:pig"})"));
}

TEST(Upgrade, AVillagersLevel) {
    EXPECT_EQ(step("VillagerRebuildLevelAndXpFix", 1955,
                   R"({id:"minecraft:villager",VillagerData:{level:1},Offers:{Recipes:[{},{},{},{},{},{}]}})"),
              shown(R"({id:"minecraft:villager",VillagerData:{level:3},Xp:50,Offers:{Recipes:[{},{},{},{},{},{}]}})"));
    EXPECT_EQ(step("VillagerRebuildLevelAndXpFix", 1955, R"({id:"minecraft:villager",VillagerData:{level:-2147483648}})"),
              shown(R"({id:"minecraft:villager",VillagerData:{level:-2147483648},Xp:150})"));
    EXPECT_EQ(step("RemoveGolemGossipFix", 1963, R"({Gossips:[{Type:"golem"},{Type:"trading"}]})"),
              shown(R"({Gossips:[{Type:"trading"}]})"));
}

TEST(Upgrade, BoatsAndPotionsBecameMany) {
    EXPECT_EQ(entity_of(R"({id:"minecraft:boat",Type:"dark_oak"})", 4066), shown(R"({id:"minecraft:dark_oak_boat"})"));
    EXPECT_EQ(entity_of(R"({id:"minecraft:boat"})", 4066), shown(R"({id:"minecraft:oak_boat"})"));
    EXPECT_EQ(entity_of(R"({id:"minecraft:chest_boat",Type:"bamboo",Items:[{Slot:0b,id:"minecraft:grass",Count:1b}]})", 3465),
              shown(R"({id:"minecraft:bamboo_chest_raft",Items:[{Slot:0b,id:"minecraft:short_grass",count:1}]})"));
    EXPECT_EQ(entity_of(R"({id:"minecraft:potion",Potion:{id:"minecraft:lingering_potion",Count:1b}})", 2500),
              shown(R"({id:"minecraft:lingering_potion",Item:{id:"minecraft:lingering_potion",count:1}})"));
    EXPECT_EQ(entity_of(R"({id:"minecraft:potion"})", 4305), shown(R"({id:"minecraft:splash_potion"})"));
}

TEST(Upgrade, ParticlesThatWereAText) {
    const auto of = [](sv particle) {
        return step("ParticleUnflatteningFix", 3818, std::string("\"").append(particle).append("\""), 4);
    };
    EXPECT_EQ(of("flame"), shown(R"({type:"minecraft:flame"})"));
    EXPECT_EQ(of("minecraft:dust 1.0 0.5 0 2"), shown(R"({type:"minecraft:dust",color:[1f,0.5f,0f],scale:2f})"));
    EXPECT_EQ(of("minecraft:dust 1.0 0.5"), shown(R"({type:"minecraft:dust"})"));
    EXPECT_EQ(
        of("block oak_stairs[facing=east , half=top]"),
        shown(R"({type:"minecraft:block",block_state:{Name:"minecraft:oak_stairs",Properties:{facing:"east",half:"top"}}})"));
    EXPECT_EQ(of("block oak_stairs[facing"), shown(R"({type:"minecraft:block",block_state:{Name:"minecraft:oak_stairs"}})"));
    EXPECT_EQ(of("item minecraft:stick{a:1}"), shown(R"({type:"minecraft:item",item:{id:"minecraft:stick",Count:1}})"));
    EXPECT_EQ(of("shriek 7"), shown(R"({type:"minecraft:shriek",delay:7})"));
    EXPECT_EQ(of("shriek 99999999999"), shown(R"({type:"minecraft:shriek"})"));
    EXPECT_EQ(of("vibration 1.5 -2.5 3 40"),
              shown(R"({type:"minecraft:vibration",arrival_in_ticks:40,destination:{type:"minecraft:block",pos:[I;1,-3,3]}})"));
    EXPECT_EQ(of("vibration 1e300 0 0 40"), shown(R"({type:"minecraft:vibration"})"));
}

TEST(Upgrade, AWaypointsIconHasAStyle) {
    EXPECT_EQ(entity_of(R"({id:"minecraft:pig",locator_bar_icon:{color:5}})", 4423),
              shown(R"({id:"minecraft:pig",locator_bar_icon:{color:5,style:"minecraft:default"}})"));
    EXPECT_EQ(entity_of(R"({id:"minecraft:pig",locator_bar_icon:{color:5}})", 4424),
              shown(R"({id:"minecraft:pig",locator_bar_icon:{color:5}})"));
}

// What came with 26.4 (V5121), and what a file from before it may not have.
TEST(Upgrade, AnIceBallHoldsAnItem) {
    EXPECT_EQ(
        entity_of(R"({id:"minecraft:ice_ball",Item:{id:"minecraft:stick",count:1,components:{"minecraft:consumable":{}}}})",
                  5122),
        shown(
            R"({id:"minecraft:ice_ball",Item:{id:"minecraft:stick",count:1,components:{"minecraft:consumable":{sound:"minecraft:entity.generic.eat"}}}})"));
    Said said;
    Tree t = tree(R"({id:"minecraft:frostbite"})");
    EXPECT_TRUE(entity(t, 5120, said));
    ASSERT_EQ(said.lines().size(), 1u);
    EXPECT_EQ(said.lines()[0].what, "minecraft:frostbite");
}

TEST(Upgrade, AnEntityOfAnotherModStaysAndIsNamed) {
    Tree t = tree(R"({id:"minecraft:pig",Passengers:[{id:"a:b"},{id:"minecraft:potion"}]})");
    Said said;
    entity(t, 3465, said);
    EXPECT_EQ(shown(t), shown(R"({id:"minecraft:pig",Passengers:[{id:"a:b"},{id:"minecraft:potion"}]})"));
    ASSERT_EQ(said.lines().size(), 1u);
    EXPECT_EQ(said.lines()[0].what, "a:b");
    EXPECT_EQ(said.lines()[0].kind, Said::Kind::kEntity);
    // One that came later than the file says it is: DataFixerUpper reads it once, and does not know it.
    EXPECT_EQ(entity_of(R"({id:"minecraft:warden",Attributes:[]})", 2975), shown(R"({id:"minecraft:warden",Attributes:[]})"));
}

// ------------------------------------------------------------------------------------------- texts

TEST(Upgrade, JsonAsGsonReadsIt) {
    const auto of = [](sv s) {
        Json j = parse_json(s);
        return !j.good ? std::string("(bad)") : j.null ? "(null)" : !j.as_tag ? "(no tag)" : shown(j.tag);
    };
    EXPECT_EQ(of(R"({"a":1,"b":true,"c":[1,"x",2.5],"d":{}})"), shown(R"({a:1b,b:1b,c:[1b,"x",2.5f],d:{}})"));
    EXPECT_EQ(of("[127,128,32768,2147483648,1.0,1e2,0.1,-0.0]"), shown("[127b,128s,32768,2147483648L,1b,100b,0.1d,0b]"));
    EXPECT_EQ(of("1e400"), shown(tree("0f")).empty() ? "" : "Infinityf");
    EXPECT_EQ(of("{a:'b';c=d}"), shown("{a:\"b\",c:\"d\"}"));
    EXPECT_EQ(of("/*x*/ # y\n hello "), "\"hello\"");
    EXPECT_EQ(of("hello // y"), "(bad)");  // (what is behind the value is asked for by a reader that is lenient no more)
    EXPECT_EQ(of("hello world"), "(bad)");
    EXPECT_EQ(of(""), "(null)");
    EXPECT_EQ(of("NULL"), "(null)");
    EXPECT_EQ(of("null x"), "(null)");
    EXPECT_EQ(of("[null]"), "(no tag)");
    EXPECT_EQ(of("[1,,2]"), "(no tag)");
    EXPECT_EQ(of(R"({"a":1,})"), "(bad)");
    EXPECT_EQ(of(R"("A\n\"\/")"), shown(R"("A\n\"/")"));
    for (const char* bad : {"{", "[", "[1", "{\"a\"", "{\"a\":", "\"a", "\"\\", "\"\\u12", "\"\\x\"", "}", "]", ",", ":", "/*",
                            "[1 2]", "{\"a\" 1}", "{]"})
        EXPECT_EQ(of(bad), "(bad)") << bad;
    EXPECT_FALSE(parse_json("{a:1}", true).good);
    EXPECT_FALSE(parse_json("'a'", true).good);
    EXPECT_FALSE(parse_json("True", true).good);
    EXPECT_FALSE(parse_json("\"a\tb\"", true).good);
    EXPECT_FALSE(parse_json("1 2", true).good);
    EXPECT_TRUE(parse_json("\"a\"", true).good);
    EXPECT_TRUE(parse_json("", true).good);
    // JsonReader.DEFAULT_NESTING_LIMIT
    EXPECT_TRUE(parse_json(std::string(255, '[') + std::string(255, ']')).good);
    EXPECT_FALSE(parse_json(std::string(256, '[') + std::string(256, ']')).good);
    EXPECT_FALSE(parse_json(std::string(60000, '[')).good);
}

TEST(Upgrade, ATextIsATag) {
    const auto of = [](sv json) {
        return block_entity_of("{id:\"minecraft:chest\",CustomName:'" + std::string(json) + "'}", 4289);
    };
    const auto is = [](sv snbt) { return shown("{id:\"minecraft:chest\",CustomName:" + std::string(snbt) + "}"); };
    EXPECT_EQ(of(R"({"text":"a","bold":"TRUE","italic":"no","extra":["b",{"text":"c"}]})"),
              is(R"({text:"a",bold:1b,italic:0b,extra:["b",{text:"c"}]})"));
    EXPECT_EQ(of("plain words"), is("\"plain words\""));
    EXPECT_EQ(of(R"({"clickEvent":{"action":"open_url","value":"https://a.b/c d"},"text":"x"})"), is(R"({text:"x"})"));
    EXPECT_EQ(of(R"({"clickEvent":{"action":"open_url","value":"https://a.b/c"},"text":"x"})"),
              is(R"({text:"x",click_event:{action:"open_url",url:"https://a.b/c"}})"));
    EXPECT_EQ(of(R"({"clickEvent":{"action":"change_page","value":"-3"},"text":"x"})"),
              is(R"({text:"x",click_event:{action:"change_page",page:1}})"));
    EXPECT_EQ(of(R"({"hoverEvent":{"action":"show_text","value":{"text":"y"}},"text":"x"})"),
              is(R"({text:"x",hover_event:{action:"show_text",value:{text:"y"}}})"));
    EXPECT_EQ(of(R"({"hoverEvent":{"action":"show_item","contents":"chain"},"text":"x"})"),
              is(R"({text:"x",hover_event:{action:"show_item",id:"minecraft:iron_chain",count:1}})"));
    EXPECT_EQ(of(R"({"hoverEvent":{"action":"show_entity","contents":{"id":"u","type":"pig","name":"n"}},"text":"x"})"),
              is(R"({text:"x",hover_event:{action:"show_entity",uuid:"u",id:"minecraft:pig",name:"n"}})"));
    EXPECT_EQ(
        of(R"({"hoverEvent":{"action":"show_item","value":"{}"},"text":"x"})"),
        is(R"({text:"x",hover_event:{action:"show_text",value:{text:"Legacy hoverEvent: {\"action\":\"show_item\",\"value\":\"{}\"}"}}})"));
}

// ------------------------------------------------------------------------------------------- a template

nbt::Error parse(nbt::Doc& doc, const base::ByteBuf& bytes) {
    return doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted);
}

std::string structure_of(std::string_view snbt, Said& said) {
    base::ByteBuf bytes, out;
    nbt::SnbtError err;
    nbt::Doc doc, now;
    EXPECT_TRUE(nbt::read_snbt_fully(snbt, bytes, err)) << snbt;
    EXPECT_EQ(parse(doc, bytes), nbt::Error::kNone);
    if (!structure(doc.root(), version_of(doc.root()), out, said)) {
        EXPECT_EQ(out.len, 0u);
        return "(as it is)";
    }
    EXPECT_EQ(parse(now, out), nbt::Error::kNone);
    EXPECT_EQ(now.size(), out.len);
    std::string s;
    nbt::print_snbt(now.root(), s);
    return s;
}

TEST(Upgrade, ATemplateOfTenVersionsAgo) {
    Said said;
    EXPECT_EQ(
        structure_of(
            R"({DataVersion:1976,size:[2,1,1],author:"me",palettes:[[{Name:"minecraft:grass"},{Name:"minecraft:cobblestone_wall",Properties:{east:"true"}}],[{Name:"minecraft:grass_path"},{Name:"a:b"}]],
                               blocks:[{pos:[0,0,0],state:0},{pos:[1,0,0],state:1,nbt:{id:"minecraft:chest",Items:[{Slot:0b,id:"minecraft:sign",Count:1b}]}},{pos:[1,0,0],state:1,nbt:{id:"minecraft:bed"}}],
                               entities:[{pos:[0.5d,0d,0.5d],blockPos:[0,0,0],nbt:{id:"minecraft:zombie_pigman",UUIDMost:1L,UUIDLeast:2L,Anger:5s}}]})",
            said),
        shown(
            std::string(R"({DataVersion:)") + std::to_string(kNow) +
            R"(,size:[2,1,1],author:"me",palettes:[[{id:"minecraft:short_grass"},{id:"minecraft:cobblestone_wall",properties:{east:"low"}}],
                    [{id:"minecraft:dirt_path"},{id:"a:b"}]],blocks:[{pos:[0,0,0],state:0},{pos:[1,0,0],state:1,nbt:{id:"minecraft:chest",Items:[{Slot:0b,id:"minecraft:sign",count:1}]}},{pos:[1,0,0],state:1}],
                    entities:[{pos:[0.5d,0d,0.5d],blockPos:[0,0,0],nbt:{id:"minecraft:zombified_piglin",UUID:[I;0,1,0,2],Anger:5s}}]})"));
    EXPECT_TRUE(said.lines().empty());
}

TEST(Upgrade, ATemplateOfNowIsReadAsItIs) {
    Said said;
    EXPECT_EQ(structure_of("{DataVersion:" + std::to_string(kNow) + R"(,palette:[{Name:"minecraft:grass"}]})", said),
              "(as it is)");
    EXPECT_EQ(structure_of(R"({DataVersion:99999,palette:[{Name:"minecraft:grass"}]})", said), "(as it is)");
    EXPECT_TRUE(said.lines().empty());
    // Without a version it is of 500 (NbtUtils.getDataVersion): older than what there is a step for, and that is said.
    EXPECT_EQ(structure_of(R"({palette:[{Name:"minecraft:grass"}]})", said),
              shown(R"({DataVersion:)" + std::to_string(kNow) + R"(,palette:[{id:"minecraft:short_grass"}]})"));
    ASSERT_EQ(said.lines().size(), 1u);
    EXPECT_EQ(said.lines()[0].kind, Said::Kind::kTooOld);
}

TEST(Upgrade, WhatIsNotAsItsVersionHasItStays) {
    Said said;
    for (const char* odd :
         {R"({DataVersion:1976,palette:{a:1},blocks:5,entities:"x"})",
          R"({DataVersion:1976,palette:[1,2],palettes:[{},[]],blocks:[[],[]],entities:[]})",
          R"({DataVersion:1976,palette:[],blocks:[{pos:[0,0,0],nbt:7},{nbt:{}},{nbt:{id:5}}],entities:[{nbt:"x"}]})"}) {
        const std::string now = structure_of(odd, said);
        EXPECT_EQ(now, shown(std::string(odd).replace(std::string(odd).find("1976"), 4, std::to_string(kNow)))) << odd;
    }
    // Each of these is of the wrong kind where a step asks for something: none may stop it.
    for (const char* id : {"chest", "sign", "banner", "furnace", "skull", "mob_spawner", "beehive", "decorated_pot", "jukebox",
                           "trial_spawner", "vault", "conduit", "beacon", "jigsaw", "lectern"})
        for (const char* value : {"1", "\"x\"", "[]", "{}", "[{}]", "[1]", "[[]]", "[I;1]", "2147483647", "-2147483648", "NaNd",
                                  "{id:1,Count:{},tag:[]}", "[{Slot:{},id:[],Count:\"\",tag:5}]"}) {
            std::string t = std::string("{id:\"minecraft:") + id + "\"";
            for (const char* name : {"Items",          "CustomName",  "Text1",      "Patterns",        "RecipesUsedSize",
                                     "Owner",          "SkullOwner",  "SpawnData",  "SpawnPotentials", "Bees",
                                     "shards",         "sherds",      "RecordItem", "TickCount",       "normal_config",
                                     "ominous_config", "server_data", "config",     "Primary",         "final_state",
                                     "Book",           "Lock",        "lock",       "front_text",      "components",
                                     "FlowerPos",      "BurnTime",    "target_uuid"})
                t.append(",").append(name).append(":").append(std::string_view(value) == "NaNd" ? "0.0d" : value);
            for (const i32 from : {1952, 2500, 2830, 3438, 3465, 3700, 3824, 4060, 4175, 4289, 4900, 5005})
                block_entity_of(t + "}", from);
        }
}

TEST(Upgrade, WhatIsDeepEnds) {
    // As deep as a tag may be: boxes in boxes, and who sits on whom.
    std::string boxes = R"({id:"minecraft:grass",Count:1b})", riders = R"({id:"minecraft:boat"})";
    for (int i = 0; i < 100; ++i) boxes = R"({id:"minecraft:shulker_box",Count:1b,tag:{BlockEntityTag:{Items:[)" + boxes + "]}}}";
    for (int i = 0; i < 200; ++i) riders = R"({id:"minecraft:boat",Passengers:[)" + riders + "]}";
    const std::string box = item_of(boxes, 3465), ridden = entity_of(riders, 3465);
    EXPECT_NE(box.find("minecraft:short_grass"), std::string::npos);
    EXPECT_EQ(ridden.find("minecraft:boat"), std::string::npos);
    // Legacy hover events in hover events, each of which is told in a string of the one about it: that grows as a power of two,
    // and is cut where a tag's string ends.
    std::string text = R"({"text":"x"})";
    for (int i = 0; i < 40; ++i)
        text =
            R"({"text":"x","hoverEvent":{"action":"show_item","value":1,"contents":{"id":"a","components":{"minecraft:custom_name":)" +
            text + "}}}}";
    Tree name = tree(R"({id:"minecraft:chest"})");
    set(name, "CustomName", nbt::upgrade::text(text));
    Said said;
    block_entity(name, 4289, said);
    EXPECT_LT(name.weight(), 1u << 20);
}

TEST(Upgrade, WhatItsVersionDoesNotKnowIsNeverTouched) {
    // The file's version decides, for what lies in a thing too: breezes came at 3689, and the steps behind that leave this one
    // alone - whatever its rider or its mount has the steps look for.
    const std::string breeze = R"({id:"minecraft:breeze",HandItems:[{id:"minecraft:grass",Count:1b}],FallDistance:1f})";
    EXPECT_EQ(entity_of(R"({id:"minecraft:zombie",Passengers:[)" + breeze + "]}", 3465),
              shown(R"({id:"minecraft:zombie",Passengers:[)" + breeze + "]}"));
    EXPECT_EQ(
        entity_of(
            R"({id:"minecraft:zombie",FallDistance:2f,HandItems:[{id:"minecraft:grass",Count:1b}],Passengers:[)" + breeze + "]}",
            3465),
        shown(
            R"({id:"minecraft:zombie",fall_distance:2d,equipment:{mainhand:{id:"minecraft:short_grass",count:1}},Passengers:[)" +
            breeze + "]}"));
    EXPECT_EQ(
        block_entity_of(
            R"({id:"minecraft:mob_spawner",SpawnData:{entity:{id:"minecraft:cow",FallDistance:1f}},SpawnPotentials:[{weight:1,data:{entity:)" +
                breeze + "}}]}",
            3465),
        shown(
            R"({id:"minecraft:mob_spawner",SpawnData:{entity:{id:"minecraft:cow",fall_distance:1d}},SpawnPotentials:[{weight:1,data:{entity:)" +
            breeze + "}}]}"));
    // In a stack, which is made anew at 3818.5: a block entity that is none, with nothing in it but its id, and with more.
    EXPECT_EQ(item_of(R"({id:"minecraft:stone",Count:1b,tag:{BlockEntityTag:{id:"a:b"}}})", 3465),
              shown(R"({id:"minecraft:stone",count:1})"));
    EXPECT_EQ(
        item_of(R"({id:"minecraft:stone",Count:1b,tag:{BlockEntityTag:{id:"a:b",Items:[{id:"minecraft:grass",Count:1b}]}}})",
                3465),
        shown(
            R"({id:"minecraft:stone",count:1,components:{"minecraft:block_entity_data":{id:"a:b",Items:[{id:"minecraft:grass",Count:1b}]}}})"));
    // A text that was a tag before texts were.
    const char* const odd = R"({id:"minecraft:chest",CustomName:{text:"a",clickEvent:{action:"open_file",value:"b"}}})";
    EXPECT_EQ(block_entity_of(odd, 3465), shown(odd));
    EXPECT_EQ(block_entity_of(R"({id:"minecraft:chest",CustomName:[{text:"a",bold:"true"}]})", 3465),
              shown(R"({id:"minecraft:chest",CustomName:[{text:"a",bold:"true"}]})"));
    EXPECT_EQ(
        entity_of(R"({id:"minecraft:area_effect_cloud",Particle:{type:"block",block_state:{Name:"minecraft:grass"}}})", 3465),
        shown(
            R"({id:"minecraft:area_effect_cloud",Particle:{type:"block",block_state:{Name:"minecraft:grass"}},potion_duration_scale:0.25f})"));
}

TEST(Upgrade, AHoverEventThatIsNoneStays) {
    const auto of = [](sv json) {
        return block_entity_of("{id:\"minecraft:chest\",CustomName:'" + std::string(json) + "'}", 3465);
    };
    const auto is = [](sv snbt) { return shown("{id:\"minecraft:chest\",CustomName:" + std::string(snbt) + "}"); };
    EXPECT_EQ(of(R"({"text":"a","hoverEvent":{"action":"show_achievement"}})"),
              is(R"({text:"a",hoverEvent:{action:"show_achievement"}})"));
    EXPECT_EQ(of(R"({"text":"a","hoverEvent":{"contents":"x"}})"), is(R"({text:"a",hoverEvent:{contents:"x"}})"));
    EXPECT_EQ(of(R"({"text":"a","hoverEvent":"x"})"), is(R"({text:"a",hoverEvent:"x"})"));
    // Beside a click event the text is written and read, and its hover event renamed with it.
    EXPECT_EQ(of(R"({"text":"a","hoverEvent":"x","clickEvent":{"action":"open_file","value":"b"}})"),
              is(R"({text:"a",hover_event:"x",click_event:{action:"open_file",path:"b"}})"));
}

TEST(Upgrade, AddressesAsJavaReadsThem) {
    for (const char* good :
         {"http://a", "HTTPS://a.b/c?d#e", "http:a", "http:///a", "http:/a", "http://?a", "http://a_b:x", "http://u@a:1/",
          "http://a/%41", "http://a/\xC3\xA9", "http://[::1]", "http://u@[1:2:3:4:5:6:7:8]:80/a", "http://[::1.2.3.4%eth0]:/",
          "http://a/?[b]", "http:a[b]", "http://a:99999999999"})
        EXPECT_TRUE(valid_uri(good)) << good;
    for (const char* bad : {"",
                            "http",
                            "http:",
                            "http:#a",
                            "http://",
                            "ftp://a",
                            "//a",
                            ":a",
                            "http://a b",
                            "http://a/[x]",
                            "http://a[",
                            "http://[",
                            "http://[]",
                            "http://[::1",
                            "http://[1:2]",
                            "http://[::1]a",
                            "http://[::12345]",
                            "http://[::1]:99999999999",
                            "http://[1::2::3]",
                            "http://a/%4",
                            "http://a/%zz",
                            "http://a#b#c",
                            "http://a|b",
                            "http://a/\xC2\xA0",
                            "http://[::1.2.3.256]"})
        EXPECT_FALSE(valid_uri(bad)) << bad;
    EXPECT_EQ(
        block_entity_of(
            R"({id:"minecraft:chest",CustomName:'{"text":"a","clickEvent":{"action":"open_url","value":"http://"}}'})", 4289),
        shown(R"({id:"minecraft:chest",CustomName:{text:"a"}})"));
}

TEST(Upgrade, AFileThatCostsTooMuchIsGivenUp) {
    // Small to read, and walked by each of the steps that its first stacks bring on.
    std::string items = R"({id:"minecraft:grass",Count:1b,tag:{Enchantments:[{id:"sweeping",lvl:1s}]}})";
    for (int i = 0; i < 1000; ++i) items += ",{}";
    const std::string snbt = R"({DataVersion:1976,blocks:[{pos:[0,0,0],state:0,nbt:{id:"minecraft:chest",Items:[)" + items +
                             R"(]}}],palette:[{Name:"minecraft:grass"}],entities:[]})";
    base::ByteBuf bytes, out;
    nbt::SnbtError err;
    nbt::Doc doc;
    ASSERT_TRUE(nbt::read_snbt_fully(snbt, bytes, err));
    ASSERT_EQ(parse(doc, bytes), nbt::Error::kNone);
    out.append("abc", 3);
    Said said;
    Work little{10000};
    EXPECT_FALSE(structure_within(doc.root(), 1976, out, said, little));
    EXPECT_EQ(out.len, 3u);
    ASSERT_EQ(said.lines().size(), 1u);
    EXPECT_EQ(said.lines()[0].kind, Said::Kind::kTooMuch);
    Work enough{1000000};
    EXPECT_TRUE(structure_within(doc.root(), 1976, out, said, enough));
    EXPECT_GT(out.len, 3u);
    EXPECT_EQ(said.lines().size(), 1u);
}

TEST(Upgrade, WhatIsSaidIsSaidOnce) {
    Said said;
    for (int i = 0; i < 1000; ++i) said.add(Said::Kind::kText, "same");
    ASSERT_EQ(said.lines().size(), 1u);
    EXPECT_EQ(said.lines()[0].times, 1000u);
    for (int i = 0; i < 1000; ++i) said.add(Said::Kind::kText, std::to_string(i) + std::string(1000, 'x'));
    EXPECT_LE(said.lines().size(), 64u);
    EXPECT_LE(said.lines().back().what.size(), 100u);
}

}  // namespace
