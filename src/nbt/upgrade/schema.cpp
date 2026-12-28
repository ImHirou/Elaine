// SPDX-License-Identifier: GPL-3.0-or-later
#include "nbt/upgrade/schema.hpp"

#include <algorithm>
#include <cstring>

#include "proto/gen/current.hpp"
#include PROTO_GEN_UPGRADE_HPP

namespace nbt::upgrade {

namespace {

constexpr i32 kAlways = 0, kStill = INT32_MAX;

// An id, and from which schema to which it is there (registerEntities, registerBlockEntities).
struct Known {
    sv id;
    i32 from = kAlways, until = kStill;
};

// What lies where in the tag of one: "a.b" is b in a, "a[]" every element of the list a. A part with "!" before it has to be
// there (DSL.fields), or what holds it is not of its type at all.
struct Place {
    sv id, name;        // ...of the first part of the path
    bool each = false;  // it is a list
    const char* rest = "";
    Ref ref = Ref::kCount;
    i32 from = kAlways, until = kStill;

    constexpr Place() = default;
    constexpr Place(sv of, const char* path, Ref r, i32 since = kAlways, i32 to = kStill)
        : id(of), ref(r), from(since), until(to) {
        sv first(path);
        if (const usize dot = first.find('.'); dot != sv::npos) {
            rest = path + dot + 1;
            first = first.substr(0, dot);
        }
        each = first.ends_with("[]");
        name = first.substr(0, first.size() - (each ? 2 : 0));
    }
};

template <usize N, class Row>
consteval std::array<Row, N> by_id(const Row (&rows)[N]) {
    std::array<Row, N> a{};
    for (usize i = 0; i < N; ++i) {  // (std::stable_sort is no constant expression yet)
        usize at = i;
        for (; at > 0 && rows[i].id < a[at - 1].id; --at) a[at] = a[at - 1];
        a[at] = rows[i];
    }
    return a;
}

constexpr Known kEntitiesRows[] = {
    // V1460, as V1470 .. V1931 left it
    {"minecraft:area_effect_cloud"},
    {"minecraft:armor_stand"},
    {"minecraft:arrow"},
    {"minecraft:bat"},
    {"minecraft:blaze"},
    {"minecraft:boat", kAlways, key_of(4067)},
    {"minecraft:cat"},
    {"minecraft:cave_spider"},
    {"minecraft:chest_minecart"},
    {"minecraft:chicken"},
    {"minecraft:cod"},
    {"minecraft:command_block_minecart"},
    {"minecraft:cow"},
    {"minecraft:creeper"},
    {"minecraft:dolphin"},
    {"minecraft:donkey"},
    {"minecraft:dragon_fireball"},
    {"minecraft:drowned"},
    {"minecraft:egg"},
    {"minecraft:elder_guardian"},
    {"minecraft:end_crystal"},
    {"minecraft:ender_dragon"},
    {"minecraft:ender_pearl"},
    {"minecraft:enderman"},
    {"minecraft:endermite"},
    {"minecraft:evoker"},
    {"minecraft:evoker_fangs"},
    {"minecraft:experience_bottle"},
    {"minecraft:experience_orb"},
    {"minecraft:eye_of_ender"},
    {"minecraft:falling_block"},
    {"minecraft:fireball"},
    {"minecraft:firework_rocket"},
    {"minecraft:fox"},
    {"minecraft:furnace_minecart"},
    {"minecraft:ghast"},
    {"minecraft:giant"},
    {"minecraft:guardian"},
    {"minecraft:hopper_minecart"},
    {"minecraft:horse"},
    {"minecraft:husk"},
    {"minecraft:illusioner"},
    {"minecraft:iron_golem"},
    {"minecraft:item"},
    {"minecraft:item_frame"},
    {"minecraft:leash_knot"},
    {"minecraft:llama"},
    {"minecraft:llama_spit"},
    {"minecraft:magma_cube"},
    {"minecraft:minecart"},
    {"minecraft:mooshroom"},
    {"minecraft:mule"},
    {"minecraft:ocelot"},
    {"minecraft:painting"},
    {"minecraft:panda"},
    {"minecraft:parrot"},
    {"minecraft:phantom"},
    {"minecraft:pig"},
    {"minecraft:pillager"},
    {"minecraft:polar_bear"},
    {"minecraft:potion", kAlways, key_of(4306)},
    {"minecraft:pufferfish"},
    {"minecraft:rabbit"},
    {"minecraft:ravager"},
    {"minecraft:salmon"},
    {"minecraft:sheep"},
    {"minecraft:shulker"},
    {"minecraft:shulker_bullet"},
    {"minecraft:silverfish"},
    {"minecraft:skeleton"},
    {"minecraft:skeleton_horse"},
    {"minecraft:slime"},
    {"minecraft:small_fireball"},
    {"minecraft:snow_golem"},
    {"minecraft:snowball"},
    {"minecraft:spawner_minecart"},
    {"minecraft:spectral_arrow"},
    {"minecraft:spider"},
    {"minecraft:squid"},
    {"minecraft:stray"},
    {"minecraft:tnt"},
    {"minecraft:tnt_minecart"},
    {"minecraft:trader_llama"},
    {"minecraft:trident"},
    {"minecraft:tropical_fish"},
    {"minecraft:turtle"},
    {"minecraft:vex"},
    {"minecraft:villager"},
    {"minecraft:vindicator"},
    {"minecraft:wandering_trader"},
    {"minecraft:witch"},
    {"minecraft:wither"},
    {"minecraft:wither_skeleton"},
    {"minecraft:wither_skull"},
    {"minecraft:wolf"},
    {"minecraft:zombie"},
    {"minecraft:zombie_horse"},
    {"minecraft:zombie_pigman", kAlways, key_of(2509)},
    {"minecraft:zombie_villager"},
    // V2100 .. V5000
    {"minecraft:bee", key_of(2100)},
    {"minecraft:bee_stinger", key_of(2100)},
    {"minecraft:hoglin", key_of(2502)},
    {"minecraft:piglin", key_of(2505)},
    {"minecraft:zombified_piglin", key_of(2509)},
    {"minecraft:strider", key_of(2519)},
    {"minecraft:zoglin", key_of(2522)},
    {"minecraft:piglin_brute", key_of(2568)},
    {"minecraft:goat", key_of(2571)},
    {"minecraft:axolotl", key_of(2686)},
    {"minecraft:glow_squid", key_of(2688)},
    {"minecraft:glow_item_frame", key_of(2688)},
    {"minecraft:marker", key_of(2707)},
    {"minecraft:frog", key_of(3078)},
    {"minecraft:tadpole", key_of(3078)},
    {"minecraft:warden", key_of(3081)},
    {"minecraft:chest_boat", key_of(3082), key_of(4067)},
    {"minecraft:allay", key_of(3083)},
    {"minecraft:camel", key_of(3203)},
    {"minecraft:item_display", key_of(3325)},
    {"minecraft:block_display", key_of(3325)},
    {"minecraft:text_display", key_of(3325)},
    {"minecraft:sniffer", key_of(3326)},
    {"minecraft:interaction", key_of(3328)},
    {"minecraft:breeze", key_of(3689)},
    {"minecraft:wind_charge", key_of(3689)},
    {"minecraft:breeze_wind_charge", key_of(3689)},
    {"minecraft:armadillo", key_of(3799)},
    {"minecraft:bogged", key_of(3816)},
    {"minecraft:ominous_item_spawner", key_of(3825)},
    {"minecraft:oak_boat", key_of(4067)},
    {"minecraft:spruce_boat", key_of(4067)},
    {"minecraft:birch_boat", key_of(4067)},
    {"minecraft:jungle_boat", key_of(4067)},
    {"minecraft:acacia_boat", key_of(4067)},
    {"minecraft:cherry_boat", key_of(4067)},
    {"minecraft:dark_oak_boat", key_of(4067)},
    {"minecraft:mangrove_boat", key_of(4067)},
    {"minecraft:bamboo_raft", key_of(4067)},
    {"minecraft:oak_chest_boat", key_of(4067)},
    {"minecraft:spruce_chest_boat", key_of(4067)},
    {"minecraft:birch_chest_boat", key_of(4067)},
    {"minecraft:jungle_chest_boat", key_of(4067)},
    {"minecraft:acacia_chest_boat", key_of(4067)},
    {"minecraft:cherry_chest_boat", key_of(4067)},
    {"minecraft:dark_oak_chest_boat", key_of(4067)},
    {"minecraft:mangrove_chest_boat", key_of(4067)},
    {"minecraft:bamboo_chest_raft", key_of(4067)},
    {"minecraft:pale_oak_boat", key_of(4070)},
    {"minecraft:pale_oak_chest_boat", key_of(4070)},
    {"minecraft:creaking", key_of(4071)},
    {"minecraft:creaking_transient", key_of(4071)},
    {"minecraft:splash_potion", key_of(4306)},
    {"minecraft:lingering_potion", key_of(4306)},
    {"minecraft:happy_ghast", key_of(4421)},
    {"minecraft:copper_golem", key_of(4531)},
    {"minecraft:mannequin", key_of(4543)},
    {"minecraft:nautilus", key_of(4648)},
    {"minecraft:zombie_nautilus", key_of(4648)},
    {"minecraft:camel_husk", key_of(4656)},
    {"minecraft:parched", key_of(4656)},
    {"minecraft:sulfur_cube", key_of(4881)},
    {"minecraft:poplar_boat", key_of(4997)},
    {"minecraft:poplar_chest_boat", key_of(4997)},
    {"minecraft:cushion", key_of(5000)},
    {"minecraft:frostbite", key_of(5121)},
    {"minecraft:ice_ball", key_of(5121)},
};
constexpr auto kEntities = by_id(kEntitiesRows);

constexpr Known kBlockEntitiesRows[] = {
    {"minecraft:banner"},
    {"minecraft:barrel"},
    {"minecraft:beacon"},
    {"minecraft:bed", kAlways, key_of(4885)},
    {"minecraft:bell"},
    {"minecraft:blast_furnace"},
    {"minecraft:brewing_stand"},
    {"minecraft:campfire"},
    {"minecraft:chest"},
    {"minecraft:command_block"},
    {"minecraft:comparator"},
    {"minecraft:conduit"},
    {"minecraft:daylight_detector"},
    {"minecraft:dispenser"},
    {"minecraft:dropper"},
    {"minecraft:enchanting_table"},
    {"minecraft:end_gateway"},
    {"minecraft:end_portal"},
    {"minecraft:ender_chest"},
    {"minecraft:furnace"},
    {"minecraft:hopper"},
    {"minecraft:jigsaw"},
    {"minecraft:jukebox"},
    {"minecraft:lectern"},
    {"minecraft:mob_spawner"},
    {"minecraft:piston"},
    {"minecraft:shulker_box"},
    {"minecraft:sign"},
    {"minecraft:skull"},
    {"minecraft:smoker"},
    {"minecraft:structure_block"},
    {"minecraft:trapped_chest"},
    {"minecraft:beehive", key_of(2100)},
    {"minecraft:sculk_sensor", key_of(2684)},
    {"minecraft:sculk_catalyst", key_of(3076)},
    {"minecraft:sculk_shrieker", key_of(3078)},
    {"minecraft:hanging_sign", key_of(3202)},
    {"minecraft:chiseled_bookshelf", key_of(3204)},
    {"minecraft:decorated_pot", key_of(3327)},
    {"minecraft:suspicious_sand", key_of(3327), key_of(3438)},
    {"minecraft:brushable_block", key_of(3438)},
    {"minecraft:calibrated_sculk_sensor", key_of(3438)},
    {"minecraft:crafter", key_of(3682)},
    {"minecraft:trial_spawner", key_of(3689)},
    {"minecraft:vault", key_of(3807)},
    {"minecraft:creaking_heart", key_of(4071)},
    {"minecraft:test_block", key_of(4302)},
    {"minecraft:test_instance_block", key_of(4302)},
    {"minecraft:copper_golem_statue", key_of(4532)},
    {"minecraft:shelf", key_of(4533)},
    {"minecraft:potent_sulfur", key_of(4881)},
};
constexpr auto kBlockEntities = by_id(kBlockEntitiesRows);

constexpr const char* kVibration = "listener.event.game_event";

constexpr Place kInEntitiesRows[] = {
    {"minecraft:area_effect_cloud", "Particle", Ref::kParticle, kAlways, key_of(4420)},
    {"minecraft:area_effect_cloud", "custom_particle", Ref::kParticle, key_of(4420)},
    {"minecraft:arrow", "inBlockState", Ref::kBlockState},
    {"minecraft:arrow", "item", Ref::kItem, key_of(3685)},
    {"minecraft:arrow", "weapon", Ref::kItem, key_of(3938)},
    {"minecraft:spectral_arrow", "inBlockState", Ref::kBlockState},
    {"minecraft:spectral_arrow", "item", Ref::kItem, key_of(3685)},
    {"minecraft:spectral_arrow", "weapon", Ref::kItem, key_of(3938)},
    {"minecraft:trident", "inBlockState", Ref::kBlockState},
    {"minecraft:trident", "Trident", Ref::kItem, kAlways, key_of(3685)},
    {"minecraft:trident", "item", Ref::kItem, key_of(3685)},
    {"minecraft:minecart", "DisplayState", Ref::kBlockState},
    {"minecraft:chest_minecart", "DisplayState", Ref::kBlockState},
    {"minecraft:chest_minecart", "Items[]", Ref::kItem},
    {"minecraft:command_block_minecart", "DisplayState", Ref::kBlockState},
    {"minecraft:command_block_minecart", "LastOutput", Ref::kText},
    {"minecraft:furnace_minecart", "DisplayState", Ref::kBlockState},
    {"minecraft:hopper_minecart", "DisplayState", Ref::kBlockState},
    {"minecraft:hopper_minecart", "Items[]", Ref::kItem},
    {"minecraft:spawner_minecart", "DisplayState", Ref::kBlockState},
    {"minecraft:tnt_minecart", "DisplayState", Ref::kBlockState},
    {"minecraft:enderman", "carriedBlockState", Ref::kBlockState},
    {"minecraft:falling_block", "BlockState", Ref::kBlockState},
    {"minecraft:falling_block", "TileEntityData", Ref::kBlockEntity},
    {"minecraft:firework_rocket", "FireworksItem", Ref::kItem},
    {"minecraft:item", "Item", Ref::kItem},
    {"minecraft:item_frame", "Item", Ref::kItem},
    {"minecraft:glow_item_frame", "Item", Ref::kItem},
    {"minecraft:potion", "Potion", Ref::kItem, kAlways, key_of(2511, 1)},
    {"minecraft:potion", "Item", Ref::kItem, key_of(2511, 1)},
    {"minecraft:splash_potion", "Item", Ref::kItem},
    {"minecraft:lingering_potion", "Item", Ref::kItem},
    {"minecraft:tnt", "block_state", Ref::kBlockState, key_of(3683)},
    {"minecraft:horse", "ArmorItem", Ref::kItem, kAlways, key_of(3808)},
    {"minecraft:horse", "SaddleItem", Ref::kItem, kAlways, key_of(4300)},
    {"minecraft:skeleton_horse", "SaddleItem", Ref::kItem, kAlways, key_of(4300)},
    {"minecraft:zombie_horse", "SaddleItem", Ref::kItem, kAlways, key_of(4300)},
    {"minecraft:donkey", "SaddleItem", Ref::kItem, kAlways, key_of(4300)},
    {"minecraft:donkey", "Items[]", Ref::kItem},
    {"minecraft:mule", "SaddleItem", Ref::kItem, kAlways, key_of(4300)},
    {"minecraft:mule", "Items[]", Ref::kItem},
    {"minecraft:llama", "SaddleItem", Ref::kItem, kAlways, key_of(4300)},
    {"minecraft:llama", "DecorItem", Ref::kItem, kAlways, key_of(3808, 1)},
    {"minecraft:llama", "Items[]", Ref::kItem},
    {"minecraft:trader_llama", "SaddleItem", Ref::kItem, kAlways, key_of(4300)},
    {"minecraft:trader_llama", "DecorItem", Ref::kItem, kAlways, key_of(3808, 2)},
    {"minecraft:trader_llama", "Items[]", Ref::kItem},
    {"minecraft:villager", "Inventory[]", Ref::kItem},
    {"minecraft:villager", "Offers.Recipes[]", Ref::kTrade},
    {"minecraft:zombie_villager", "Offers.Recipes[]", Ref::kTrade},
    {"minecraft:wandering_trader", "Inventory[]", Ref::kItem},
    {"minecraft:wandering_trader", "Offers.Recipes[]", Ref::kTrade},
    {"minecraft:pillager", "Inventory[]", Ref::kItem},
    {"minecraft:piglin", "Inventory[]", Ref::kItem},
    {"minecraft:allay", "Inventory[]", Ref::kItem},
    {"minecraft:allay", kVibration, Ref::kGameEvent},
    {"minecraft:warden", kVibration, Ref::kGameEvent},
    {"minecraft:item_display", "item", Ref::kItem},
    {"minecraft:block_display", "block_state", Ref::kBlockState},
    {"minecraft:text_display", "text", Ref::kText},
    {"minecraft:ominous_item_spawner", "item", Ref::kItem},
    {"minecraft:chest_boat", "Items[]", Ref::kItem},
    {"minecraft:oak_chest_boat", "Items[]", Ref::kItem},
    {"minecraft:spruce_chest_boat", "Items[]", Ref::kItem},
    {"minecraft:birch_chest_boat", "Items[]", Ref::kItem},
    {"minecraft:jungle_chest_boat", "Items[]", Ref::kItem},
    {"minecraft:acacia_chest_boat", "Items[]", Ref::kItem},
    {"minecraft:cherry_chest_boat", "Items[]", Ref::kItem},
    {"minecraft:dark_oak_chest_boat", "Items[]", Ref::kItem},
    {"minecraft:mangrove_chest_boat", "Items[]", Ref::kItem},
    {"minecraft:bamboo_chest_raft", "Items[]", Ref::kItem},
    {"minecraft:pale_oak_chest_boat", "Items[]", Ref::kItem},
    {"minecraft:poplar_chest_boat", "Items[]", Ref::kItem},
    {"minecraft:ice_ball", "Item", Ref::kItem},
};
constexpr auto kInEntities = by_id(kInEntitiesRows);

constexpr Place kInBlockEntitiesRows[] = {
    // V1458.nameableInventory
    {"minecraft:barrel", "Items[]", Ref::kItem},
    {"minecraft:barrel", "CustomName", Ref::kText},
    {"minecraft:blast_furnace", "Items[]", Ref::kItem},
    {"minecraft:blast_furnace", "CustomName", Ref::kText},
    {"minecraft:brewing_stand", "Items[]", Ref::kItem},
    {"minecraft:brewing_stand", "CustomName", Ref::kText},
    {"minecraft:chest", "Items[]", Ref::kItem},
    {"minecraft:chest", "CustomName", Ref::kText},
    {"minecraft:crafter", "Items[]", Ref::kItem},
    {"minecraft:crafter", "CustomName", Ref::kText},
    {"minecraft:dispenser", "Items[]", Ref::kItem},
    {"minecraft:dispenser", "CustomName", Ref::kText},
    {"minecraft:dropper", "Items[]", Ref::kItem},
    {"minecraft:dropper", "CustomName", Ref::kText},
    {"minecraft:furnace", "Items[]", Ref::kItem},
    {"minecraft:furnace", "CustomName", Ref::kText},
    {"minecraft:hopper", "Items[]", Ref::kItem},
    {"minecraft:hopper", "CustomName", Ref::kText},
    {"minecraft:shulker_box", "Items[]", Ref::kItem},
    {"minecraft:shulker_box", "CustomName", Ref::kText},
    {"minecraft:smoker", "Items[]", Ref::kItem},
    {"minecraft:smoker", "CustomName", Ref::kText},
    {"minecraft:trapped_chest", "Items[]", Ref::kItem},
    {"minecraft:trapped_chest", "CustomName", Ref::kText},
    // V1458.nameable
    {"minecraft:banner", "CustomName", Ref::kText},
    {"minecraft:beacon", "CustomName", Ref::kText},
    {"minecraft:enchanting_table", "CustomName", Ref::kText},

    {"minecraft:beehive", "Bees[].EntityData", Ref::kEntity, kAlways, key_of(3818)},
    {"minecraft:beehive", "bees[].entity_data", Ref::kEntity, key_of(3818)},
    {"minecraft:brushable_block", "item", Ref::kItem},
    {"minecraft:suspicious_sand", "item", Ref::kItem},
    {"minecraft:campfire", "Items[]", Ref::kItem},
    {"minecraft:chiseled_bookshelf", "Items[]", Ref::kItem},
    {"minecraft:shelf", "Items[]", Ref::kItem},
    {"minecraft:command_block", "CustomName", Ref::kText},
    {"minecraft:command_block", "LastOutput", Ref::kText},
    {"minecraft:decorated_pot", "shards[]", Ref::kItemName, kAlways, key_of(3448)},
    {"minecraft:decorated_pot", "sherds[]", Ref::kItemName, key_of(3448), key_of(4996, 1)},
    {"minecraft:decorated_pot", "sherds.back", Ref::kItem, key_of(4996, 1)},
    {"minecraft:decorated_pot", "sherds.left", Ref::kItem, key_of(4996, 1)},
    {"minecraft:decorated_pot", "sherds.right", Ref::kItem, key_of(4996, 1)},
    {"minecraft:decorated_pot", "sherds.front", Ref::kItem, key_of(4996, 1)},
    {"minecraft:decorated_pot", "item", Ref::kItem},
    {"minecraft:jigsaw", "final_state", Ref::kFlatState},
    {"minecraft:jukebox", "RecordItem", Ref::kItem},
    {"minecraft:lectern", "Book", Ref::kItem},
    {"minecraft:piston", "blockState", Ref::kBlockState},
    {"minecraft:sculk_sensor", kVibration, Ref::kGameEvent},
    {"minecraft:sculk_shrieker", kVibration, Ref::kGameEvent},
    {"minecraft:skull", "custom_name", Ref::kText},
    // V99.sign, V3439.sign
    {"minecraft:sign", "Text1", Ref::kText, kAlways, key_of(3439)},
    {"minecraft:sign", "Text2", Ref::kText, kAlways, key_of(3439)},
    {"minecraft:sign", "Text3", Ref::kText, kAlways, key_of(3439)},
    {"minecraft:sign", "Text4", Ref::kText, kAlways, key_of(3439)},
    {"minecraft:sign", "FilteredText1", Ref::kText, kAlways, key_of(3439)},
    {"minecraft:sign", "FilteredText2", Ref::kText, kAlways, key_of(3439)},
    {"minecraft:sign", "FilteredText3", Ref::kText, kAlways, key_of(3439)},
    {"minecraft:sign", "FilteredText4", Ref::kText, kAlways, key_of(3439)},
    {"minecraft:sign", "front_text.messages[]", Ref::kText, key_of(3439)},
    {"minecraft:sign", "front_text.filtered_messages[]", Ref::kText, key_of(3439)},
    {"minecraft:sign", "back_text.messages[]", Ref::kText, key_of(3439)},
    {"minecraft:sign", "back_text.filtered_messages[]", Ref::kText, key_of(3439)},
    {"minecraft:hanging_sign", "Text1", Ref::kText, kAlways, key_of(3439, 1)},
    {"minecraft:hanging_sign", "Text2", Ref::kText, kAlways, key_of(3439, 1)},
    {"minecraft:hanging_sign", "Text3", Ref::kText, kAlways, key_of(3439, 1)},
    {"minecraft:hanging_sign", "Text4", Ref::kText, kAlways, key_of(3439, 1)},
    {"minecraft:hanging_sign", "FilteredText1", Ref::kText, kAlways, key_of(3439, 1)},
    {"minecraft:hanging_sign", "FilteredText2", Ref::kText, kAlways, key_of(3439, 1)},
    {"minecraft:hanging_sign", "FilteredText3", Ref::kText, kAlways, key_of(3439, 1)},
    {"minecraft:hanging_sign", "FilteredText4", Ref::kText, kAlways, key_of(3439, 1)},
    {"minecraft:hanging_sign", "front_text.messages[]", Ref::kText, key_of(3439, 1)},
    {"minecraft:hanging_sign", "front_text.filtered_messages[]", Ref::kText, key_of(3439, 1)},
    {"minecraft:hanging_sign", "back_text.messages[]", Ref::kText, key_of(3439, 1)},
    {"minecraft:hanging_sign", "back_text.filtered_messages[]", Ref::kText, key_of(3439, 1)},

    {"minecraft:test_instance_block", "data.error_message", Ref::kText},
    {"minecraft:test_instance_block", "errors[].text", Ref::kText},
    {"minecraft:trial_spawner", "spawn_potentials[].!data.!entity", Ref::kEntity},
    {"minecraft:trial_spawner", "spawn_data.!entity", Ref::kEntity},
    {"minecraft:vault", "config.key_item", Ref::kItem},
    {"minecraft:vault", "server_data.items_to_eject[]", Ref::kItem},
    {"minecraft:vault", "shared_data.display_item", Ref::kItem},
};
constexpr auto kInBlockEntities = by_id(kInBlockEntitiesRows);

// The types that have no id to go by: `id` is empty.
constexpr Place kInAnyEntity[] = {
    // ENTITY_TREE, ENTITY, ENTITY_EQUIPMENT (V1460, V4301)
    {{}, "Passengers[]", Ref::kEntity},
    {{}, "CustomName", Ref::kText},
    {{}, "ArmorItems[]", Ref::kItem, kAlways, key_of(4301)},
    {{}, "HandItems[]", Ref::kItem, kAlways, key_of(4301)},
    {{}, "body_armor_item", Ref::kItem, kAlways, key_of(4301)},
    {{}, "saddle", Ref::kItem, kAlways, key_of(4301)},
    {{}, "equipment.mainhand", Ref::kItem, key_of(4301)},
    {{}, "equipment.offhand", Ref::kItem, key_of(4301)},
    {{}, "equipment.feet", Ref::kItem, key_of(4301)},
    {{}, "equipment.legs", Ref::kItem, key_of(4301)},
    {{}, "equipment.chest", Ref::kItem, key_of(4301)},
    {{}, "equipment.head", Ref::kItem, key_of(4301)},
    {{}, "equipment.body", Ref::kItem, key_of(4301)},
    {{}, "equipment.saddle", Ref::kItem, key_of(4301)},
};
constexpr Place kInAnyBlockEntity[] = {{{}, "components", Ref::kComponents, key_of(3818, 3)}};
constexpr Place kInItem[] = {
    // V99.itemStackTag
    {{}, "id", Ref::kItemName},
    {{}, "tag.EntityTag", Ref::kEntity, kAlways, key_of(3818, 5)},
    {{}, "tag.BlockEntityTag", Ref::kBlockEntity, kAlways, key_of(3818, 5)},
    {{}, "tag.CanDestroy[]", Ref::kBlockName, kAlways, key_of(3818, 5)},
    {{}, "tag.CanPlaceOn[]", Ref::kBlockName, kAlways, key_of(3818, 5)},
    {{}, "tag.Items[]", Ref::kItem, kAlways, key_of(3818, 5)},
    {{}, "tag.ChargedProjectiles[]", Ref::kItem, kAlways, key_of(3818, 5)},
    {{}, "tag.pages[]", Ref::kText, kAlways, key_of(3818, 5)},
    {{}, "tag.display.Name", Ref::kText, kAlways, key_of(3818, 5)},
    {{}, "tag.display.Lore[]", Ref::kText, kAlways, key_of(3818, 5)},
    // V3818_5
    {{}, "components", Ref::kComponents, key_of(3818, 5)},
};
constexpr Place kInComponents[] = {
    // V3818_3, V4059, V4307, V4996
    {{}, "minecraft:bees[].entity_data", Ref::kEntity},
    {{}, "minecraft:block_entity_data", Ref::kBlockEntity},
    {{}, "minecraft:bundle_contents[]", Ref::kItem},
    {{}, "minecraft:can_break.predicates[].blocks", Ref::kBlockName, kAlways, key_of(4307)},
    {{}, "minecraft:can_break.predicates[].blocks[]", Ref::kBlockName, kAlways, key_of(4307)},
    {{}, "minecraft:can_break.blocks", Ref::kBlockName, key_of(4307)},
    {{}, "minecraft:can_break.blocks[]", Ref::kBlockName, key_of(4307)},
    {{}, "minecraft:can_break[].blocks", Ref::kBlockName, key_of(4307)},
    {{}, "minecraft:can_break[].blocks[]", Ref::kBlockName, key_of(4307)},
    {{}, "minecraft:can_place_on.predicates[].blocks", Ref::kBlockName, kAlways, key_of(4307)},
    {{}, "minecraft:can_place_on.predicates[].blocks[]", Ref::kBlockName, kAlways, key_of(4307)},
    {{}, "minecraft:can_place_on.blocks", Ref::kBlockName, key_of(4307)},
    {{}, "minecraft:can_place_on.blocks[]", Ref::kBlockName, key_of(4307)},
    {{}, "minecraft:can_place_on[].blocks", Ref::kBlockName, key_of(4307)},
    {{}, "minecraft:can_place_on[].blocks[]", Ref::kBlockName, key_of(4307)},
    {{}, "minecraft:charged_projectiles[]", Ref::kItem},
    {{}, "minecraft:container[].item", Ref::kItem},
    {{}, "minecraft:entity_data", Ref::kEntity},
    {{}, "minecraft:pot_decorations[]", Ref::kItemName, kAlways, key_of(4996)},
    {{}, "minecraft:pot_decorations.back", Ref::kItem, key_of(4996)},
    {{}, "minecraft:pot_decorations.left", Ref::kItem, key_of(4996)},
    {{}, "minecraft:pot_decorations.right", Ref::kItem, key_of(4996)},
    {{}, "minecraft:pot_decorations.front", Ref::kItem, key_of(4996)},
    {{}, "minecraft:food.using_converts_to", Ref::kItem, kAlways, key_of(4059)},
    {{}, "minecraft:custom_name", Ref::kText},
    {{}, "minecraft:item_name", Ref::kText},
    {{}, "minecraft:lore[]", Ref::kText},
    {{}, "minecraft:written_book_content.pages[].raw", Ref::kText},
    {{}, "minecraft:written_book_content.pages[].filtered", Ref::kText},
    {{}, "minecraft:use_remainder", Ref::kItem, key_of(4059)},
    {{}, "minecraft:equippable.allowed_entities", Ref::kEntityName, key_of(4059)},
    {{}, "minecraft:equippable.allowed_entities[]", Ref::kEntityName, key_of(4059)},
    {{}, "minecraft:sulfur_cube_content", Ref::kItem, key_of(4059)},
};
constexpr Place kInSpawner[] = {
    // V1460, V2831
    {{}, "SpawnPotentials[].!Entity", Ref::kEntity, kAlways, key_of(2831)},
    {{}, "SpawnData", Ref::kEntity, kAlways, key_of(2831)},
    {{}, "SpawnPotentials[].!data.!entity", Ref::kEntity, key_of(2831)},
    {{}, "SpawnData.!entity", Ref::kEntity, key_of(2831)},
};
constexpr Place kInTrade[] = {{{}, "buy", Ref::kItem}, {{}, "buyB", Ref::kItem}, {{}, "sell", Ref::kItem}};
constexpr Place kInParticle[] = {
    {{}, "item", Ref::kItem, key_of(3818, 4)},
    {{}, "block_state", Ref::kBlockState, key_of(3818, 4)},
};
constexpr Place kInText[] = {
    {{}, "extra[]", Ref::kText, key_of(4290)},
    {{}, "separator", Ref::kText, key_of(4290)},
};
// V4290, V4292: what a hover event holds is by its action.
constexpr Place kInHoverRows[] = {
    {"show_text", "hoverEvent.contents", Ref::kText, key_of(4290), key_of(4292)},
    {"show_item", "hoverEvent.contents", Ref::kItem, key_of(4290), key_of(4292)},
    {"show_entity", "hoverEvent.type", Ref::kEntityName, key_of(4290), key_of(4292)},
    {"show_entity", "hoverEvent.name", Ref::kText, key_of(4290), key_of(4292)},
    {"show_text", "hover_event.value", Ref::kText, key_of(4292)},
    {"show_item", "hover_event", Ref::kItem, key_of(4292)},
    {"show_entity", "hover_event.id", Ref::kEntityName, key_of(4292)},
    {"show_entity", "hover_event.name", Ref::kText, key_of(4292)},
};
constexpr auto kInHover = by_id(kInHoverRows);

bool has(std::span<const Known> all, sv id, i32 key) {
    const auto it = std::ranges::lower_bound(all, id, {}, &Known::id);
    return it != all.end() && it->id == id && key >= it->from && key < it->until;
}

std::span<const Place> of_id(std::span<const Place> all, sv id) {
    const auto [first, last] = std::ranges::equal_range(all, id, {}, &Place::id);
    return {first, last};
}

// The first part of a path: its name, whether it has to be there, whether it is a list, and the rest ("" for the last).
struct Part {
    sv name;
    bool needed, each;
    const char* rest;
    explicit Part(const char* path) {
        needed = *path == '!';
        path += needed;
        const char* const dot = std::strchr(path, '.');
        const usize n = dot ? static_cast<usize>(dot - path) : std::strlen(path);
        each = n >= 2 && path[n - 1] == ']';
        name = {path, n - (each ? 2 : 0)};
        rest = dot ? dot + 1 : "";
    }
};

sv other_name(std::span<const proto::gen::upgrade::Pair> all, sv from) {
    const auto it = std::ranges::lower_bound(all, from, {}, &proto::gen::upgrade::Pair::from);
    return it != all.end() && it->from == from ? it->to : sv();
}

// V99.addNames, of the maps V704 and V705 have: whose an item's tags are is by what the item is.
void add_names(Tree& stack) {
    Tree* const tag = get(stack, "tag");
    if (!tag || tag->type() != kCompound) return;
    const std::string item = namespaced(text_or(get(stack, "id"), "minecraft:air"));
    if (Tree* const block_entity = get(*tag, "BlockEntityTag"))
        if (const sv id = other_name(proto::gen::upgrade::kBlockEntityOfItem, item); !id.empty())
            set(*block_entity, "id", text(id));
    if (Tree* const entity = get(*tag, "EntityTag"); entity && !get(*entity, "id"))
        if (const sv id = other_name(proto::gen::upgrade::kEntityOfItem, item); !id.empty()) set(*entity, "id", text(id));
}

void with_namespace(Tree* name) {
    if (is_text(name) && lacks_namespace(name->str())) *name = text(namespaced(name->str()));
}

}  // namespace

bool has_entity(sv id, i32 key) { return has(kEntities, id, key); }
bool has_block_entity(sv id, i32 key) { return has(kBlockEntities, id, key); }

bool Walk::reads(Ref ref, const Tree& t) const {
    switch (ref) {
        case Ref::kFlatState:
        case Ref::kBlockName:
        case Ref::kItemName:
        case Ref::kEntityName:
        case Ref::kGameEvent: return t.type() == kString;
        case Ref::kText: return t.type() == kString || (key >= key_of(4290) && !is_aside(t));
        case Ref::kParticle: return t.type() == kString || (key >= key_of(3818, 4) && !is_aside(t));
        case Ref::kBlockEntity:
        case Ref::kEntity: {
            const Tree* const id = get(t, "id");
            if (!is_text(id) || is_aside(t)) return false;
            const bool entity = ref == Ref::kEntity;
            const auto known = [&](sv name) {
                const bool is = entity ? has_entity(name, key) : has_block_entity(name, key);
                if (!is && said) said->add(entity ? Said::Kind::kEntity : Said::Kind::kBlockEntity, name);
                return is;
            };
            return lacks_namespace(id->str()) ? known(namespaced(id->str())) : known(id->str());
        }
        default: return true;  // (DSL.optionalFields: a tag that has nothing of it is one all the same)
    }
}

bool Walk::reads_now(Ref ref, Tree& t) const {
    if (reads(ref, t)) return true;
    if (!reading || is_aside(t)) return false;
    if (t.type() == kCompound && (ref == Ref::kEntity || ref == Ref::kBlockEntity)) {
        set(t, kAside, of_bool(true));
        *aside = true;
    } else if ((t.type() == kCompound || t.type() == kList) && (ref == Ref::kText || ref == Ref::kParticle)) {
        Tree wrap = map();
        set(wrap, kAside, std::move(t));
        t = std::move(wrap);
        *aside = true;
    }
    return false;
}

// Is there, under `in`, what a path of parts that all have to be there leads to?
bool Walk::holds(Tree& in, const char* path, Ref ref) const {
    const Part part(path);
    if (!part.needed) return true;
    Tree* const next = get(in, part.name);
    if (!next) return false;
    return *part.rest ? holds(*next, part.rest, ref) : reads_now(ref, *next);
}

void Walk::place(Tree& in, const char* path, Ref ref) const {
    const Part part(path);
    if (Tree* const next = get(in, part.name)) at(*next, part.each, part.rest, ref);
}

// What the part of a path came to, and what is left of the path.
void Walk::at(Tree& t, bool each, const char* rest, Ref ref) const {
    if (!each) {
        if (*rest) {
            if (holds(t, rest, ref)) place(t, rest, ref);
        } else if (reads_now(ref, t)) {
            go(ref, t);
        }
        return;
    }
    const std::span<Tree> all = elements(t);
    work.charge(all.size());
    // (A list is of its type if each of its elements is.)
    bool is = true;
    for (Tree& e : all) {
        is = (*rest ? holds(e, rest, ref) : reads_now(ref, e)) && is;
        if (!is && !reading) return;
    }
    if (!is) return;
    for (Tree& e : all) {
        if (*rest)
            place(e, rest, ref);
        else
            go(ref, e);
    }
}

void Walk::things(Ref owner, Tree& t) const {
    // By what is there and not by what may be: a stack has three components, and there are thirty places in them.
    const auto each = [&](std::span<const Place> places) {
        if (places.empty() || !t.fields()) return;
        work.charge(t.fields()->size);
        for (Tree::Entry& e : t.own_fields().all()) {
            if (!e.value) continue;
            const sv name = e.name();
            for (const Place& p : places)
                if (p.name == name && key >= p.from && key < p.until) at(e.value, p.each, p.rest, p.ref);
        }
    };
    if (t.type() != kCompound && t.type() != kList) return;
    switch (owner) {
        case Ref::kEntity: {
            each(kInAnyEntity);
            const std::string id(text_or(get(t, "id")));
            each(of_id(kInEntities, id));
            if (id == "minecraft:spawner_minecart") go(Ref::kSpawner, t);
            break;
        }
        case Ref::kBlockEntity: {
            each(kInAnyBlockEntity);
            const std::string id(text_or(get(t, "id")));
            each(of_id(kInBlockEntities, id));
            if (id == "minecraft:mob_spawner") go(Ref::kSpawner, t);
            break;
        }
        case Ref::kItem:
            each(kInItem);
            if (key < key_of(3818, 5))
                if (Tree* const tag = get(t, "tag"))
                    if (Tree* const pages = get(*tag, "filtered_pages"); pages && pages->fields()) {
                        // DSL.compoundList: of its type if each of its values is.
                        const std::span<Tree::Entry> all = pages->own_fields().all();
                        if (std::ranges::all_of(all, [](const Tree::Entry& e) { return !e.value || e.value.type() == kString; }))
                            for (Tree::Entry& e : all)
                                if (e.value) go(Ref::kText, e.value);
                    }
            break;
        case Ref::kComponents:
            if (key >= key_of(3818, 3)) each(kInComponents);
            break;
        case Ref::kSpawner: each(kInSpawner); break;
        case Ref::kTrade: each(kInTrade); break;
        case Ref::kParticle: each(kInParticle); break;
        case Ref::kText:
            if (key < key_of(4290)) break;
            if (t.type() == kList) {
                for (Tree& e : elements(t)) go(Ref::kText, e);
                break;
            }
            each(kInText);
            if (Tree* const hover = get(t, key < key_of(4292) ? "hoverEvent" : "hover_event"))
                each(of_id(kInHover, std::string(text_or(get(*hover, "action")))));
            break;
        default: break;
    }
}

void Walk::read(Ref ref, Tree& t) const {
    switch (ref) {
        case Ref::kBlockName:
        case Ref::kItemName:
        case Ref::kEntityName:
        case Ref::kGameEvent: with_namespace(&t); break;
        case Ref::kEntity:
        case Ref::kBlockEntity: with_namespace(get(t, "id")); break;
        case Ref::kItem:
            if (key < key_of(3818, 5)) {
                add_names(t);
            } else if (t.type() == kString) {
                Tree stack = map();
                set(stack, "id", std::move(t));
                set(stack, "count", of_int(1));
                t = std::move(stack);
            }
            break;
        default: break;
    }
}

void Walk::go(Ref ref, Tree& t) const {
    if (work.left == 0) return;
    work.charge(1);
    if (reading) read(ref, t);
    things(ref, t);
    if (want & bit(ref)) on(self, ref, t);
}

}  // namespace nbt::upgrade
