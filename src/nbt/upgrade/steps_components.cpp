// SPDX-License-Identifier: GPL-3.0-or-later
// Item stacks with components (1.20.5 on), and components wherever they are.
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#include "nbt/upgrade/json.hpp"
#include "nbt/upgrade/steps.hpp"
#include "proto/gen/current.hpp"
#include PROTO_GEN_UPGRADE_HPP

namespace nbt::upgrade {

namespace {

constexpr sv kOminousBanner = "block.minecraft.ominous_banner";

sv mapped(std::span<const proto::gen::upgrade::Pair> all, sv from) {
    const auto it = std::ranges::lower_bound(all, from, {}, &proto::gen::upgrade::Pair::from);
    return it != all.end() && it->from == from ? it->to : sv();
}

// UUID.toString
std::string uuid_text(const i32 (&n)[4]) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    for (int i = 0; i < 32; ++i) {
        if (i == 8 || i == 12 || i == 16 || i == 20) s += '-';
        s += kHex[static_cast<u32>(n[i / 8]) >> (28 - i % 8 * 4) & 15];
    }
    return s;
}

// ExtraDataFixUtils.fixComponentsIds: a component's id stands in three places - with its value, behind a "!" where it is taken
// off its item, and in the list of what a tooltip hides. What was `from` is each of `to` (none: it is gone) in the last two, and
// with `values` in the first as well. Every id that is looked at has its namespace afterwards.
void fix_component_ids(Tree& t, sv from, std::initializer_list<sv> to, bool values) {
    const auto each = [&](sv id, auto&& put) {
        const std::string whole = namespaced(id);
        if (whole != from) return put(sv(whole));
        for (const sv now : to) put(now);
    };
    if (Tree* const display = get(t, "minecraft:tooltip_display"))
        if (Tree* const hidden = get(*display, "hidden_components"); hidden && hidden->type() == kList) {
            Tree now = list();
            for (Tree& e : elements(*hidden)) {
                if (is_text(&e))
                    each(e.str(), [&](sv id) { push(now, text(id)); });
                else
                    push(now, std::move(e));
            }
            *hidden = std::move(now);
        }
    if (t.type() != kCompound || !t.fields()) return;
    const auto changes = [&](sv name) {
        const bool taken_off = name.starts_with(kTakenOff);
        if (taken_off) name.remove_prefix(1);
        return (taken_off || values) && (name == from || lacks_namespace(name));
    };
    if (std::ranges::none_of(t.fields()->all(), [&](const Tree::Entry& e) { return e.value && changes(e.name()); })) return;
    Tree now = map();
    for (Tree::Entry& e : t.own_fields().all()) {
        if (!e.value) continue;
        const sv name = e.name();
        if (!changes(name)) {
            set(now, name, std::move(e.value));
            continue;
        }
        const bool taken_off = name.starts_with(kTakenOff);
        each(name.substr(taken_off ? 1 : 0),
             [&](sv id) { set(now, taken_off ? std::string(kTakenOff).append(id) : std::string(id), copy(e.value)); });
    }
    t = std::move(now);
}

}  // namespace

// ---------------------------------------------------------------------------- 1.20.5, 1.21

void lodestone_compass_component(Tree& t, const Step&, Said&) {
    fix_component_ids(t, "minecraft:lodestone_target", {"minecraft:lodestone_tracker"}, false);
    rename(t, "minecraft:lodestone_target", "minecraft:lodestone_tracker", [](Tree& c) {
        Tree pos = take(c, "pos"), dimension = take(c, "dimension");
        if (!pos || !dimension) return;
        Tree target = map();
        set(target, "pos", std::move(pos));
        set(target, "dimension", std::move(dimension));
        set(c, "target", std::move(target));
    });
}

// ItemStackCustomNameToOverrideComponentFix: what loot had named is no name a player gave.
void item_custom_name_to_override(Tree& t, const Step&, Said&) {
    static constexpr sv kMaps[] = {"filled_map.buried_treasure", "filled_map.explorer_jungle", "filled_map.explorer_swamp",
                                   "filled_map.mansion",         "filled_map.monument",        "filled_map.trial_chambers",
                                   "filled_map.village_desert",  "filled_map.village_plains",  "filled_map.village_savanna",
                                   "filled_map.village_snowy",   "filled_map.village_taiga"};
    Tree* const components = get(t, "components");
    if (!components) return;
    const std::string key = translation_of(get(*components, "minecraft:custom_name"));
    const bool banner = text_or(get(t, "id")) == "minecraft:white_banner";
    if (banner ? key == kOminousBanner : std::ranges::find(kMaps, sv(key)) != std::end(kMaps))
        rename(*components, "minecraft:custom_name", "minecraft:item_name");
}

// AttributeModifierIdFix.fixModifiers: a UUID and a name are one id, and two of the same are one modifier.
void fix_modifiers(Tree& modifiers) {
    if (modifiers.type() != kList) return;
    std::unordered_map<std::string, usize> places;  // (a file may hold a million of them)
    Tree to = list();
    const auto put = [&](std::string id, Tree& m, bool add) {
        const auto [at, is_new] = places.try_emplace(std::move(id), places.size());
        if (!is_new && add) {
            Tree& had = elements(to)[at->second];
            set(had, "amount", of_double(double_or(get(had, "amount"), 0) + double_or(get(m, "amount"), 0)));
            return;
        }
        drop(m, "uuid");
        drop(m, "name");
        set(m, "id", text(at->first));
        if (is_new)
            push(to, std::move(m));
        else
            elements(to)[at->second] = std::move(m);
    };
    for (Tree& m : elements(modifiers)) {
        if (m.type() != kCompound) continue;
        i32 uuid[4];
        const bool has_uuid = four_ints(get(m, "uuid"), uuid);
        const std::string by = has_uuid ? uuid_text(uuid) : std::string();
        if (const sv known = mapped(proto::gen::upgrade::kModifierOfUuid, by); !known.empty())
            put(std::string(known), m, false);
        else if (const sv name = mapped(proto::gen::upgrade::kModifierOfName, text_or(get(m, "name"))); !name.empty())
            put(std::string(name), m, true);
        else
            put("minecraft:" + (has_uuid ? by : std::string("unknown")), m, false);
    }
    modifiers = std::move(to);
}

void item_attribute_modifier_id(Tree& t, const Step&, Said&) {
    Tree* const components = get(t, "components");
    Tree* const attributes = components ? get(*components, "minecraft:attribute_modifiers") : nullptr;
    if (Tree* const modifiers = attributes ? get(*attributes, "modifiers") : nullptr) fix_modifiers(*modifiers);
}

bool ominous_banner_rarity(Tree& components) {
    Tree* const name = get(components, "minecraft:item_name");
    if (translation_of(name) != kOminousBanner) return false;
    *name = text(json_object("translate", kOminousBanner));
    set(components, "minecraft:rarity", text("uncommon"));
    return true;
}

void ominous_banner_item_rarity(Tree& t, const Step&, Said&) {
    if (Tree* const components = get(t, "components")) ominous_banner_rarity(*components);
}

std::string attribute_without_prefix(sv id) {
    const std::string whole = namespaced(id);
    for (const sv prefix : {"minecraft:generic.", "minecraft:horse.", "minecraft:player.", "minecraft:zombie."})
        if (whole.starts_with(prefix)) return "minecraft:" + whole.substr(prefix.size());
    return std::string(id);
}

std::string attribute_name_tag(sv id) {
    return std::string(id == "minecraft:nameplate_distance" ? sv("minecraft:name_tag_distance") : id);
}

// AttributesRenameFix.fixDataComponentsOld: {modifiers: [{type, ...}]}
void component_attribute_id_prefix(Tree& t, const Step&, Said&) {
    if (Tree* const attributes = get(t, "minecraft:attribute_modifiers"))
        for (Tree& m : elements(get(*attributes, "modifiers"))) fix_string(get(m, "type"), attribute_without_prefix);
}
// ...fixDataComponents: [{type, ...}]
void component_nameplate_to_name_tag(Tree& t, const Step&, Said&) {
    for (Tree& m : elements(get(t, "minecraft:attribute_modifiers"))) fix_string(get(m, "type"), attribute_name_tag);
}

// ---------------------------------------------------------------------------- 1.21.2 .. 1.21.4

void food_to_consumable(Tree& t, const Step&, Said&) {
    Tree* const food = get(t, "minecraft:food");
    if (!food) return;
    const Tree seconds = take(*food, "eat_seconds");
    Tree effects = take(*food, "effects"), remainder = take(*food, "using_converts_to");
    Tree on_consume = list();
    for (Tree& e : elements(effects)) {
        Tree given = list(), effect = map();
        push(given, take(e, "effect"));
        set(effect, "type", text("minecraft:apply_effects"));
        set(effect, "effects", std::move(given));
        set(effect, "probability", of_float(float_or(get(e, "probability"), 1)));
        push(on_consume, std::move(effect));
    }
    Tree consumable = map();
    set(consumable, "consume_seconds", of_float(float_or(&seconds, 1.6f)));
    set(consumable, "on_consume_effects", std::move(on_consume));
    set(t, "minecraft:use_remainder", std::move(remainder));
    set(t, "minecraft:consumable", std::move(consumable));
}

void fire_resistant_to_damage_resistant(Tree& t, const Step&, Said&) {
    fix_component_ids(t, "minecraft:fire_resistant", {"minecraft:damage_resistant"}, false);
    rename(t, "minecraft:fire_resistant", "minecraft:damage_resistant", [](Tree& c) {
        c = map();
        set(c, "types", text("#minecraft:is_fire"));
    });
}

Tree fix_lock(const Tree& lock) {
    if (!is_text(&lock) || lock.str().empty()) return {};
    std::string name = "\"";
    for (const char c : lock.str()) {
        if (c == '"' || c == '\\') name += '\\';
        name += c;
    }
    name += '"';
    Tree components = map(), to = map();
    set(components, "minecraft:custom_name", text(name));
    set(to, "components", std::move(components));
    return to;
}

void lock_component_predicate(Tree& t, const Step&, Said&) {
    fix_component_ids(t, "minecraft:lock", {"minecraft:lock"}, false);
    rename(t, "minecraft:lock", "minecraft:lock", [](Tree& lock) { lock = fix_lock(lock); });
}

bool is_broken_lock(const Tree& lock) {
    if (lock.type() != kCompound || lock.size() != 1) return false;
    const Tree* const components = get(lock, "components");
    return components && components->type() == kCompound && components->size() == 1 &&
           text_or(get(*components, "minecraft:custom_name")) == "\"\"";
}

void invalid_lock_component(Tree& t, const Step&, Said&) {
    fix_component_ids(t, "minecraft:lock", {"minecraft:lock"}, false);
    if (const Tree* const lock = get(t, "minecraft:lock"); lock && is_broken_lock(*lock)) drop(t, "minecraft:lock");
}

void equippable_asset_rename(Tree& t, const Step&, Said&) {
    if (Tree* const equippable = get(t, "minecraft:equippable")) rename(*equippable, "model", "asset_id");
}

void custom_model_data_expand(Tree& t, const Step&, Said&) {
    Tree* const data = get(t, "minecraft:custom_model_data");
    if (!data) return;
    Tree floats = list(), to = map();
    push(floats, of_float(float_or(data, 0)));
    set(to, "floats", std::move(floats));
    *data = std::move(to);
}

// ---------------------------------------------------------------------------- 1.21.5 on

void entity_spawner_item_variant(Tree& t, const Step&, Said&) {
    static constexpr sv kPatterns[2][6] = {{"kob", "sunstreak", "snooper", "dasher", "brinely", "spotty"},
                                           {"flopper", "stripey", "glitter", "blockfish", "betty", "clayfish"}};
    static constexpr sv kAxolotls[] = {"lucy", "wild", "gold", "cyan", "blue"};
    Tree* const components = get(t, "components");
    if (!components) return;
    const sv id = text_or(get(t, "id"));
    if (id == "minecraft:painting") {
        Tree* const entity = get(*components, "minecraft:entity_data");
        if (!entity || text_or(get(*entity, "id")) != "minecraft:painting") return;
        Tree variant = take(*entity, "variant");
        if (entity->size() == 1) drop(*components, "minecraft:entity_data");
        set(*components, "minecraft:painting/variant", std::move(variant));
        return;
    }
    Tree* const data = get(*components, "minecraft:bucket_entity_data");
    if (!data) return;
    if (id == "minecraft:salmon_bucket") {
        set(*components, "minecraft:salmon/size", take(*data, "type"));
    } else if (id == "minecraft:axolotl_bucket") {
        if (!is_number(get(*data, "Variant"))) return;
        const Tree variant = take(*data, "Variant");
        const i32 n = int_or(&variant, 0);
        set(*components, "minecraft:axolotl/variant", text(kAxolotls[n >= 0 && n < 5 ? n : 0]));
    } else if (id == "minecraft:tropical_fish_bucket") {
        if (!is_number(get(*data, "BucketVariantTag"))) return;
        const Tree variant = take(*data, "BucketVariantTag");
        const u32 packed = static_cast<u32>(int_or(&variant, 0));
        const u32 base = packed & 0xFF, pattern = packed >> 8 & 0xFF;
        set(*components, "minecraft:tropical_fish/pattern", text(base < 2 && pattern < 6 ? kPatterns[base][pattern] : sv("kob")));
        set(*components, "minecraft:tropical_fish/base_color", text(dye_color(static_cast<i32>(packed >> 16 & 0xFF))));
        set(*components, "minecraft:tropical_fish/pattern_color", text(dye_color(static_cast<i32>(packed >> 24))));
    }
}

namespace {

// The order a java.util.HashSet<String> hands out what was put in it: by its table. (The names are ASCII, and not two of them
// alike.)
void hash_order(std::vector<sv>& names) {
    const auto spread = [](sv s) {
        u32 h = 0;
        for (const char c : s) h = h * 31 + static_cast<u8>(c);
        return h ^ h >> 16;
    };
    u32 table = 16;
    while (names.size() * 4 > table * 3) table *= 2;
    std::ranges::stable_sort(names, {}, [&](sv s) { return spread(s) & (table - 1); });
}

}  // namespace

void tooltip_display(Tree& t, const Step&, Said&) {
    std::vector<sv> hidden;
    const auto shown = [&](Tree& component, sv type) {
        const Tree show = take(component, "show_in_tooltip");
        if (!bool_or(&show, true)) hidden.push_back(type);
    };
    for (const sv type : {"minecraft:can_place_on", "minecraft:can_break"})
        if (Tree* const component = get(t, type); component && get(*component, "predicates")) {
            shown(*component, type);
            *component = take(*component, "predicates");
        }
    static constexpr struct {
        sv type, field;
    } kComponents[] = {{"minecraft:trim", {}},
                       {"minecraft:unbreakable", {}},
                       {"minecraft:dyed_color", "rgb"},
                       {"minecraft:attribute_modifiers", "modifiers"},
                       {"minecraft:enchantments", "levels"},
                       {"minecraft:stored_enchantments", "levels"},
                       {"minecraft:jukebox_playable", "song"}};
    for (const auto& c : kComponents) {
        Tree* const component = get(t, c.type);
        if (!component) continue;
        shown(*component, c.type);
        if (c.field.empty()) continue;
        if (Tree inner = take(*component, c.field)) *component = std::move(inner);
    }
    const bool hide = static_cast<bool>(take(t, "minecraft:hide_tooltip"));
    if (take(t, "minecraft:hide_additional_tooltip"))
        for (const sv type :
             {"minecraft:banner_patterns", "minecraft:bees", "minecraft:block_entity_data", "minecraft:block_state",
              "minecraft:bundle_contents", "minecraft:charged_projectiles", "minecraft:container", "minecraft:container_loot",
              "minecraft:firework_explosion", "minecraft:fireworks", "minecraft:instrument", "minecraft:map_id",
              "minecraft:painting/variant", "minecraft:pot_decorations", "minecraft:potion_contents",
              "minecraft:tropical_fish/pattern", "minecraft:written_book_content"})
            if (get(t, type)) hidden.push_back(type);
    if (hidden.empty() && !hide) return;
    hash_order(hidden);
    Tree types = list(), display = map();
    for (const sv type : hidden) push(types, text(type));
    set(display, "hide_tooltip", of_bool(hide));
    set(display, "hidden_components", std::move(types));
    set(t, "minecraft:tooltip_display", std::move(display));
}

void trident_animation(Tree& t, const Step&, Said&) {
    fix_component_ids(t, "minecraft:consumable", {"minecraft:consumable"}, false);
    if (Tree* const consumable = get(t, "minecraft:consumable"))
        if (Tree* const animation = get(*consumable, "animation"); text_or(animation) == "spear") *animation = text("trident");
}

// RemoveBlockEntityTagFix, "ItemRemoveBlockEntityTagFix"
void item_remove_bed(Tree& t, const Step&, Said&) {
    Tree* const components = get(t, "components");
    const Tree* const tag = components ? get(*components, "minecraft:block_entity_data") : nullptr;
    if (tag && namespaced(text_or(get(*tag, "id"))) == "minecraft:bed") drop(*components, "minecraft:block_entity_data");
}

void unpack_pot(Tree& sherds) {
    static constexpr sv kSides[4] = {"back", "left", "right", "front"};
    if (sherds.type() != kList) return;
    Tree to = map();
    for (usize i = 0; i < 4; ++i) {
        const std::span<Tree> all = elements(sherds);
        const sv id = i < all.size() ? text_or(&all[i], "minecraft:brick") : sv("minecraft:brick");
        if (id.empty()) return;
        Tree stack = map();
        set(stack, "id", text(id));
        set(to, kSides[i], std::move(stack));
    }
    sherds = std::move(to);
}

void pot_decorations_component(Tree& t, const Step&, Said&) {
    if (Tree* const sherds = get(t, "minecraft:pot_decorations")) unpack_pot(*sherds);
}

void swing_animation_split(Tree& t, const Step&, Said&) {
    fix_component_ids(t, "minecraft:swing_animation", {"minecraft:attack_animation", "minecraft:interact_animation"}, true);
}

void explorer_map_item(Tree& t, const Step&, Said&) {
    static constexpr struct {
        sv decoration, item, key;
    } kMaps[] = {
        {"minecraft:mansion", "minecraft:woodland_explorer_map", "filled_map.mansion"},
        {"minecraft:monument", "minecraft:ocean_explorer_map", "filled_map.monument"},
        {"minecraft:trial_chambers", "minecraft:trial_explorer_map", "filled_map.trial_chambers"},
        {"minecraft:jungle_temple", "minecraft:jungle_explorer_map", "filled_map.explorer_jungle"},
        {"minecraft:swamp_hut", "minecraft:swamp_explorer_map", "filled_map.explorer_swamp"},
        {"minecraft:village_desert", "minecraft:desert_village_map", "filled_map.village_desert"},
        {"minecraft:village_plains", "minecraft:plains_village_map", "filled_map.village_plains"},
        {"minecraft:village_savanna", "minecraft:savanna_village_map", "filled_map.village_savanna"},
        {"minecraft:village_snowy", "minecraft:snowy_village_map", "filled_map.village_snowy"},
        {"minecraft:village_taiga", "minecraft:taiga_village_map", "filled_map.village_taiga"},
        {"minecraft:red_x", "minecraft:buried_treasure_map", "filled_map.buried_treasure"},
    };
    Tree* const components = get(t, "components");
    const Tree* const decorations = components ? get(*components, "minecraft:map_decorations") : nullptr;
    const Tree* const marked = decorations ? get(*decorations, "+") : nullptr;
    if (!marked) return;
    const std::string type = namespaced(text_or(get(*marked, "type")));
    for (const auto& m : kMaps)
        if (m.decoration == type) {
            set(t, "id", text(m.item));
            if (plain_translation_of(get(*components, "minecraft:item_name")) == m.key) drop(*components, "minecraft:item_name");
            return;
        }
}

// RemoveDataComponentFix, "MapColorComponentRemovalFix"
void map_color_component_removal(Tree& t, const Step&, Said&) { fix_component_ids(t, "minecraft:map_color", {}, true); }
void remove_block_transformer_component(Tree& t, const Step&, Said&) { drop(t, "minecraft:block_transformer"); }

void unfilled_buried_treasure_map(Tree& t, const Step&, Said&) {
    Tree* const components = get(t, "components");
    Tree* const name = components ? get(*components, "minecraft:item_name") : nullptr;
    if (plain_translation_of(name) == "filled_map.buried_treasure")
        set(*name, "translate", text("item.minecraft.buried_treasure_map"));
}

// ---------------------------------------------------------------------------- 26.4

// DefaultComponentSoundRemainderFix: a sound that is not named was the default until 26.4, and is none since.
void default_component_sound(Tree& t, const Step&, Said&) {
    const auto unless_there = [](Tree& component, sv field, sv sound) {
        if (!get(component, field)) set(component, field, text(sound));
    };
    if (Tree* const equippable = get(t, "minecraft:equippable")) {
        unless_there(*equippable, "equip_sound", "minecraft:item.armor.equip_generic");
        unless_there(*equippable, "shearing_sound", "minecraft:item.shears.snip");
    }
    if (Tree* const consumable = get(t, "minecraft:consumable"))
        unless_there(*consumable, "sound", "minecraft:entity.generic.eat");
}

}  // namespace nbt::upgrade
