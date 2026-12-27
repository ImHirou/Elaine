// SPDX-License-Identifier: GPL-3.0-or-later
// Item stacks as they were until 1.20.5 - an id, a count, a tag -, and the step that makes components of the tag
// (ItemStackComponentizationFix, 3818.5).
#include <algorithm>

#include "base/java_number.hpp"
#include "nbt/upgrade/json.hpp"
#include "nbt/upgrade/steps.hpp"

namespace nbt::upgrade {

void ominous_banner_rename(Tree& t, const Step& step, Said& said) {
    Tree* const tag = get(t, "tag");
    Tree* const display = tag ? get(*tag, "display") : nullptr;
    if (!display) return;
    // (The same replacement in the same kind of text as the banner's own name has.)
    Tree name = map();
    set(name, "CustomName", take(*display, "Name"));
    ominous_banner_block_entity_rename(name, step, said);
    set(*display, "Name", take(name, "CustomName"));
}

void item_stack_uuid(Tree& t, const Step&, Said&) {
    Tree* const tag = get(t, "tag");
    if (!tag) return;
    for (Tree& e : elements(get(*tag, "AttributeModifiers"))) uuid_of_longs(e, "UUIDMost", "UUIDLeast", "UUID");
    if (text_or(get(t, "id")) == "minecraft:player_head")
        if (Tree* const owner = get(*tag, "SkullOwner")) uuid_of_string(*owner, "Id", "Id");
}

void item_attributes_rename_legacy(Tree& t, const Step& step, Said& said) {
    Tree* const tag = get(t, "tag");
    if (!tag) return;
    for (Tree& e : elements(get(*tag, "AttributeModifiers")))
        if (Tree* const name = get(e, "AttributeName")) rename_name(*name, step, said);
}

void goat_horn_id(Tree& t, const Step&, Said&) {
    static constexpr sv kInstruments[] = {"minecraft:ponder_goat_horn", "minecraft:sing_goat_horn",   "minecraft:seek_goat_horn",
                                          "minecraft:feel_goat_horn",   "minecraft:admire_goat_horn", "minecraft:call_goat_horn",
                                          "minecraft:yearn_goat_horn",  "minecraft:dream_goat_horn"};
    Tree* const tag = get(t, "tag");
    if (!tag) return;
    const Tree variant = take(*tag, "SoundVariant");
    const i32 id = int_or(&variant, 0);
    set(*tag, "instrument", text(kInstruments[id >= 0 && id < 8 ? id : 0]));
}

void filtered_books(Tree& t, const Step&, Said&) {
    if (Tree* const tag = get(t, "tag")) {
        drop(*tag, "filtered_title");
        drop(*tag, "filtered_pages");
    }
}

// ItemStackSpawnEggFix("minecraft:pig_spawn_egg"): an egg is what it says it spawns.
void item_stack_spawn_egg(Tree& t, const Step&, Said&) {
    static constexpr sv kEggs[] = {"minecraft:bat",
                                   "minecraft:blaze",
                                   "minecraft:cave_spider",
                                   "minecraft:chicken",
                                   "minecraft:cow",
                                   "minecraft:creeper",
                                   "minecraft:donkey",
                                   "minecraft:elder_guardian",
                                   "minecraft:ender_dragon",
                                   "minecraft:enderman",
                                   "minecraft:endermite",
                                   "minecraft:evocation_illager",
                                   "minecraft:ghast",
                                   "minecraft:guardian",
                                   "minecraft:horse",
                                   "minecraft:husk",
                                   "minecraft:iron_golem",
                                   "minecraft:llama",
                                   "minecraft:magma_cube",
                                   "minecraft:mooshroom",
                                   "minecraft:mule",
                                   "minecraft:ocelot",
                                   "minecraft:pufferfish",
                                   "minecraft:parrot",
                                   "minecraft:pig",
                                   "minecraft:polar_bear",
                                   "minecraft:rabbit",
                                   "minecraft:sheep",
                                   "minecraft:shulker",
                                   "minecraft:silverfish",
                                   "minecraft:skeleton",
                                   "minecraft:skeleton_horse",
                                   "minecraft:slime",
                                   "minecraft:snow_golem",
                                   "minecraft:spider",
                                   "minecraft:squid",
                                   "minecraft:stray",
                                   "minecraft:turtle",
                                   "minecraft:vex",
                                   "minecraft:villager",
                                   "minecraft:vindication_illager",
                                   "minecraft:witch",
                                   "minecraft:wither",
                                   "minecraft:wither_skeleton",
                                   "minecraft:wolf",
                                   "minecraft:zombie",
                                   "minecraft:zombie_horse",
                                   "minecraft:zombie_pigman",
                                   "minecraft:zombie_villager"};
    const Tree* const tag = get(t, "tag");
    const Tree* const entity = tag ? get(*tag, "EntityTag") : nullptr;
    if (!entity || !is_text(get(*entity, "id"))) return;
    const std::string id = namespaced(get(*entity, "id")->str());
    set(t, "id",
        text(std::ranges::find(kEggs, sv(id)) != std::end(kEggs) ? id + "_spawn_egg" : std::string("minecraft:pig_spawn_egg")));
}

void item_effect_duration(Tree& t, const Step&, Said&) {
    if (Tree* const tag = get(t, "tag")) fix_effect_durations(get(*tag, "CustomPotionEffects"));
}

void item_mob_effect_id(Tree& t, const Step&, Said& said) {
    Tree* const tag = get(t, "tag");
    if (!tag) return;
    if (text_or(get(t, "id")) != "minecraft:suspicious_stew")
        return update_mob_effect_list(*tag, "CustomPotionEffects", "custom_potion_effects", said);
    Tree all = take(*tag, "Effects");
    if (all.type() != kList) return;
    for (Tree& e : elements(all)) {
        mob_effect_name(e, "EffectId", "id", said);
        rename(e, "EffectDuration", "duration");
    }
    set(*tag, "effects", std::move(all));
}

void rename_enchantments(Tree& t, const Step& step, Said& said) {
    Tree* const tag = get(t, "tag");
    if (!tag) return;
    for (const sv name : {"Enchantments", "StoredEnchantments"})
        for (Tree& e : elements(get(*tag, name)))
            if (Tree* const id = get(e, "id")) rename_name(*id, step, said);
}

void compass_block_pos_format(Tree& t, const Step&, Said&) {
    Tree* const tag = get(t, "tag");
    if (Tree* const pos = tag ? get(*tag, "LodestonePos") : nullptr) fix_block_pos(*pos);
}

// ---------------------------------------------------------------------------- ItemStackComponentizationFix

namespace {

constexpr i32 kHideEnchantments = 1, kHideModifiers = 2, kHideUnbreakable = 4, kHideCanDestroy = 8, kHideCanPlace = 16,
              kHideAdditional = 32, kHideDye = 64, kHideUpgrades = 128;

// ItemStackData
struct Stack {
    std::string item;
    Tree tag, components = map();

    bool is(sv id) const { return item == id; }
    void component(sv type, Tree value) { set(components, type, std::move(value)); }
    void move(sv name, sv type) { component(type, take(tag, name)); }              // moveTagToComponent
    void into(sv name, Tree& target, sv to) { set(target, to, take(tag, name)); }  // moveTagInto
    void hide(Tree& component, i32 flags, i32 flag) const {
        if (flags & flag) set(component, "show_in_tooltip", of_bool(false));
    }
};

sv trimmed(sv s) {  // String.trim
    while (!s.empty() && static_cast<u8>(s.front()) <= ' ') s.remove_prefix(1);
    while (!s.empty() && static_cast<u8>(s.back()) <= ' ') s.remove_suffix(1);
    return s;
}

std::string number_text(const Tree& n) {  // Number.toString
    switch (n.type()) {
        case kFloat: return base::java_float(float_or(&n, 0));
        case kDouble: return base::java_double(double_or(&n, 0));
        default: return std::to_string(long_or(&n, 0));
    }
}

void fix_block_state_tag(Tree& state) {
    static constexpr sv kBooleans[] = {"attached",
                                       "bottom",
                                       "conditional",
                                       "disarmed",
                                       "drag",
                                       "enabled",
                                       "extended",
                                       "eye",
                                       "falling",
                                       "hanging",
                                       "has_bottle_0",
                                       "has_bottle_1",
                                       "has_bottle_2",
                                       "has_record",
                                       "has_book",
                                       "inverted",
                                       "in_wall",
                                       "lit",
                                       "locked",
                                       "occupied",
                                       "open",
                                       "persistent",
                                       "powered",
                                       "short",
                                       "signal_fire",
                                       "snowy",
                                       "triggered",
                                       "unstable",
                                       "waterlogged",
                                       "berries",
                                       "bloom",
                                       "shrieking",
                                       "can_summon",
                                       "up",
                                       "down",
                                       "north",
                                       "east",
                                       "south",
                                       "west",
                                       "slot_0_occupied",
                                       "slot_1_occupied",
                                       "slot_2_occupied",
                                       "slot_3_occupied",
                                       "slot_4_occupied",
                                       "slot_5_occupied",
                                       "cracked",
                                       "crafting"};
    if (state.type() != kCompound || !state.fields()) return;
    for (Tree::Entry& e : state.own_fields().all()) {
        if (!e.value.numeric()) continue;
        if (std::ranges::find(kBooleans, e.name()) != std::end(kBooleans))
            e.value = text(bool_or(&e.value, false) ? "true" : "false");
        else
            e.value = text(number_text(e.value));
    }
}

void fix_block_entity_tag(Stack& stack, Tree& t, sv id) {
    stack.component("minecraft:lock", take(t, "Lock"));
    if (Tree table = take(t, "LootTable")) {
        const Tree seed = take(t, "LootTableSeed");
        Tree loot = map();
        set(loot, "loot_table", std::move(table));
        if (const i64 n = long_or(&seed, 0); n != 0) set(loot, "seed", of_long(n));
        stack.component("minecraft:container_loot", std::move(loot));
    }
    static constexpr sv kContainers[] = {"minecraft:shulker_box",   "minecraft:chest",
                                         "minecraft:trapped_chest", "minecraft:furnace",
                                         "minecraft:ender_chest",   "minecraft:dispenser",
                                         "minecraft:dropper",       "minecraft:brewing_stand",
                                         "minecraft:hopper",        "minecraft:barrel",
                                         "minecraft:smoker",        "minecraft:blast_furnace",
                                         "minecraft:campfire",      "minecraft:chiseled_bookshelf",
                                         "minecraft:crafter"};
    if (id == "minecraft:skull") {
        stack.component("minecraft:note_block_sound", take(t, "note_block_sound"));
    } else if (id == "minecraft:decorated_pot") {
        stack.component("minecraft:pot_decorations", take(t, "sherds"));
        if (Tree item = take(t, "item")) {
            Tree slot = map(), all = list();
            set(slot, "slot", of_int(0));
            set(slot, "item", std::move(item));
            push(all, std::move(slot));
            stack.component("minecraft:container", std::move(all));
        }
    } else if (id == "minecraft:banner") {
        stack.component("minecraft:banner_patterns", take(t, "patterns"));
        if (const Tree base = take(t, "Base"); is_number(&base))
            stack.component("minecraft:base_color", text(dye_color(int_or(&base, 0))));
    } else if (std::ranges::find(kContainers, id) != std::end(kContainers)) {
        Tree items = take(t, "Items");
        if (elements(items).empty()) return;
        for (Tree& e : elements(items)) {
            const Tree slot = take(e, "Slot");
            Tree at = map();
            set(at, "slot", of_int(int_or(&slot, 0) & 255));
            set(at, "item", std::move(e));
            e = std::move(at);
        }
        stack.component("minecraft:container", std::move(items));
    } else if (id == "minecraft:beehive") {
        stack.component("minecraft:bees", take(t, "bees"));
    }
}

void fix_enchantments(Stack& stack, sv name, sv type, bool hide) {
    Tree raw = take(stack.tag, name);
    Tree levels = map();
    for (const Tree& e : elements(raw)) {
        const Tree *const id = get(e, "id"), *const level = get(e, "lvl");
        if (!is_text(id) || !is_number(level)) continue;
        if (const i32 n = std::clamp(int_or(level, 0), 0, 255); n > 0) set(levels, id->str(), of_int(n));
    }
    const bool none = is_empty_map(levels);
    if (!none || hide) {
        Tree component = map();
        set(component, "levels", std::move(levels));
        if (hide) set(component, "show_in_tooltip", of_bool(false));
        stack.component(type, std::move(component));
    }
    if (raw && none) stack.component("minecraft:enchantment_glint_override", of_bool(true));
}

void fix_display(Stack& stack, i32 flags) {
    const bool was = get(stack.tag, "display") != nullptr;
    Tree none = map();
    Tree& display = was ? *get(stack.tag, "display") : none;
    if (Tree name = take(display, "Name"); name && is_strict_json(name))
        stack.component("minecraft:custom_name", std::move(name));
    if (Tree lore = take(display, "Lore")) {
        Tree lines = list();
        for (Tree& e : elements(lore))
            if (is_strict_json(e)) push(lines, std::move(e));
        stack.component("minecraft:lore", std::move(lines));
    }
    const Tree color = take(display, "color");
    if (const bool hidden = flags & kHideDye; is_number(&color) || hidden) {
        Tree dyed = map();
        set(dyed, "rgb", of_int(int_or(&color, 10511680)));
        stack.hide(dyed, flags, kHideDye);
        stack.component("minecraft:dyed_color", std::move(dyed));
    }
    if (const Tree key = take(display, "LocName"); is_text(&key))
        stack.component("minecraft:item_name", text(json_object("translate", key.str())));
    if (stack.is("minecraft:filled_map")) stack.component("minecraft:map_color", take(display, "MapColor"));
    if (was && is_empty_map(display)) drop(stack.tag, "display");
}

// fixBlockStatePredicate: "minecraft:chest[facing=north]{Items:[]}"
Tree block_predicate(sv s) {
    const usize bracket = s.find('['), brace = s.find('{');
    Tree to = map();
    set(to, "blocks", text(trimmed(s.substr(0, std::min(bracket, brace)))));
    if (const usize end = s.find(']'); bracket != sv::npos && end != sv::npos && end > bracket) {
        Tree state = map();
        sv rest = s.substr(bracket + 1, end - bracket - 1);
        while (!rest.empty()) {
            const usize comma = rest.find(',');
            const sv property = rest.substr(0, comma);
            rest = comma == sv::npos ? sv() : rest.substr(comma + 1);
            const usize is = property.find('=');
            if (is != sv::npos) set(state, trimmed(property.substr(0, is)), text(trimmed(property.substr(is + 1))));
        }
        set(to, "state", std::move(state));
    }
    if (const usize end = s.find('}'); brace != sv::npos && end != sv::npos && end > brace)
        set(to, "nbt", text(s.substr(brace, end + 1 - brace)));
    return to;
}

void fix_block_state_predicates(Stack& stack, sv name, sv type, i32 flags, i32 flag) {
    Tree predicates = take(stack.tag, name);
    if (!predicates) return;
    if (predicates.type() != kList) predicates = list();
    for (Tree& e : elements(predicates))
        if (is_text(&e)) e = block_predicate(e.str());
    Tree component = map();
    set(component, "predicates", std::move(predicates));
    stack.hide(component, flags, flag);
    stack.component(type, std::move(component));
}

void fix_attribute_modifiers(Stack& stack, i32 flags) {
    Tree modifiers = take(stack.tag, "AttributeModifiers");
    if (!modifiers) return;
    if (modifiers.type() != kList) modifiers = list();
    for (Tree& e : elements(modifiers)) {
        Tree to = map();
        set(to, "name", text(""));
        set(to, "amount", of_double(0));
        set(to, "operation", text("add_value"));
        set(to, "type", take(e, "AttributeName"));
        set(to, "slot", take(e, "Slot"));
        set(to, "uuid", take(e, "UUID"));
        set(to, "name", take(e, "Name"));
        set(to, "amount", take(e, "Amount"));
        if (const Tree operation = take(e, "Operation")) {
            const i32 id = int_or(&operation, 0);
            set(to, "operation", text(id == 1 ? "add_multiplied_base" : id == 2 ? "add_multiplied_total" : "add_value"));
        }
        e = std::move(to);
    }
    Tree component = map();
    set(component, "modifiers", std::move(modifiers));
    stack.hide(component, flags, kHideModifiers);
    stack.component("minecraft:attribute_modifiers", std::move(component));
}

void fix_map(Stack& stack) {
    static constexpr sv kTypes[] = {
        "player",        "frame",          "red_marker",        "blue_marker",       "target_x",
        "target_point",  "player_off_map", "player_off_limits", "mansion",           "monument",
        "banner_white",  "banner_orange",  "banner_magenta",    "banner_light_blue", "banner_yellow",
        "banner_lime",   "banner_pink",    "banner_gray",       "banner_light_gray", "banner_cyan",
        "banner_purple", "banner_blue",    "banner_brown",      "banner_green",      "banner_red",
        "banner_black",  "red_x",          "village_desert",    "village_plains",    "village_savanna",
        "village_snowy", "village_taiga",  "jungle_temple",     "swamp_hut"};
    stack.move("map", "minecraft:map_id");
    Tree was = take(stack.tag, "Decorations");
    Tree decorations = map();
    for (const Tree& e : elements(was)) {
        const i32 type = int_or(get(e, "type"), 0);
        const sv id = text_or(get(e, "id"));
        if (get(decorations, id)) continue;  // ("(first, second) -> first")
        Tree to = map();
        set(to, "type", text(kTypes[type >= 0 && type < static_cast<i32>(std::size(kTypes)) ? type : 0]));
        set(to, "x", of_double(double_or(get(e, "x"), 0)));
        set(to, "z", of_double(double_or(get(e, "z"), 0)));
        set(to, "rotation", of_float(static_cast<float>(double_or(get(e, "rot"), 0))));
        set(decorations, id, std::move(to));
    }
    if (!is_empty_map(decorations)) stack.component("minecraft:map_decorations", std::move(decorations));
}

void fix_potion_contents(Stack& stack) {
    Tree contents = map();
    if (Tree potion = take(stack.tag, "Potion"); is_text(&potion) && potion.str() != "minecraft:empty")
        set(contents, "potion", std::move(potion));
    stack.into("CustomPotionColor", contents, "custom_color");
    stack.into("custom_potion_effects", contents, "custom_effects");
    if (!is_empty_map(contents)) stack.component("minecraft:potion_contents", std::move(contents));
}

Tree filtered_text(sv raw, const Tree* filtered) {
    Tree to = map();
    set(to, "raw", text(raw));
    if (filtered) set(to, "filtered", text(text_or(filtered)));
    return to;
}

Tree fix_book_pages(Stack& stack) {
    Tree pages = take(stack.tag, "pages");
    const Tree filtered = take(stack.tag, "filtered_pages");
    if (elements(pages).empty()) return {};
    u32 at = 0;
    for (Tree& e : elements(pages)) e = filtered_text(text_or(&e), get(filtered, std::to_string(at++)));
    return pages;
}

void fix_written_book(Stack& stack) {
    Tree pages = fix_book_pages(stack), content = map();
    const Tree title = take(stack.tag, "title"), filtered = take(stack.tag, "filtered_title");
    set(content, "title", filtered_text(text_or(&title), is_text(&filtered) ? &filtered : nullptr));
    stack.into("author", content, "author");
    stack.into("resolved", content, "resolved");
    stack.into("generation", content, "generation");
    set(content, "pages", std::move(pages));
    stack.component("minecraft:written_book_content", std::move(content));
}

void fix_lodestone_tracker(Stack& stack) {
    Tree pos = take(stack.tag, "LodestonePos"), dimension = take(stack.tag, "LodestoneDimension");
    if (!pos && !dimension) return;
    const Tree tracked = take(stack.tag, "LodestoneTracked");
    Tree component = map();
    if (pos && dimension) {
        Tree target = map();
        set(target, "pos", std::move(pos));
        set(target, "dimension", std::move(dimension));
        set(component, "target", std::move(target));
    }
    if (!bool_or(&tracked, true)) set(component, "tracked", of_bool(false));
    stack.component("minecraft:lodestone_tracker", std::move(component));
}

void fix_firework_explosion(Tree& t) {
    static constexpr sv kShapes[] = {"small_ball", "large_ball", "star", "creeper", "burst"};
    if (t.type() != kCompound) return;
    const Tree type = take(t, "Type");
    const i32 id = int_or(&type, 0);
    set(t, "shape", text(kShapes[id >= 0 && id < 5 ? id : 0]));
    rename(t, "Colors", "colors");
    rename(t, "FadeColors", "fade_colors");
    rename(t, "Trail", "has_trail");
    rename(t, "Flicker", "has_twinkle");
}

void fix_fireworks(Stack& stack) {
    if (stack.is("minecraft:firework_star")) {
        Tree* const was = get(stack.tag, "Explosion");
        if (!was) return;
        Tree explosion = copy(*was);
        fix_firework_explosion(explosion);
        stack.component("minecraft:firework_explosion", std::move(explosion));
        for (const sv name : {"Type", "Colors", "FadeColors", "Trail", "Flicker"}) drop(*was, name);
        if (is_empty_map(*was)) drop(stack.tag, "Explosion");
        return;
    }
    Tree* const was = get(stack.tag, "Fireworks");
    if (!was) return;
    Tree explosions = take(*was, "Explosions");
    const Tree flight = take(*was, "Flight");
    if (explosions.type() != kList) explosions = list();
    for (Tree& e : elements(explosions)) fix_firework_explosion(e);
    Tree component = map();
    set(component, "explosions", std::move(explosions));
    set(component, "flight_duration", of_byte(static_cast<i8>(int_or(&flight, 0))));
    stack.component("minecraft:fireworks", std::move(component));
    if (is_empty_map(*was)) drop(stack.tag, "Fireworks");
}

bool among(std::initializer_list<sv> all, sv id) { return std::ranges::find(all, id) != all.end(); }

void fix_item_stack(Stack& stack) {
    const Tree hide = take(stack.tag, "HideFlags");
    const i32 flags = int_or(&hide, 0);
    // moveTagToComponent(name, type, default): the default as it is, an int - a nought of another type is moved.
    const auto unless_nought = [&](sv name, sv type) {
        Tree v = take(stack.tag, name);
        if (v.type() != kInt || int_or(&v, 0) != 0) stack.component(type, std::move(v));
    };
    unless_nought("Damage", "minecraft:damage");
    unless_nought("RepairCost", "minecraft:repair_cost");
    stack.move("CustomModelData", "minecraft:custom_model_data");
    if (Tree state = take(stack.tag, "BlockStateTag")) {
        fix_block_state_tag(state);
        stack.component("minecraft:block_state", std::move(state));
    }
    stack.move("EntityTag", "minecraft:entity_data");
    if (Tree* const block_entity = get(stack.tag, "BlockEntityTag"); block_entity && block_entity->type() == kCompound) {
        const std::string id = namespaced(text_or(get(*block_entity, "id")));
        fix_block_entity_tag(stack, *block_entity, id);
        // (Nothing left but the id: it is no block entity any more.)
        if (block_entity->size() == (get(*block_entity, "id") ? 1u : 0u) + (is_aside(*block_entity) ? 1u : 0u))
            drop(stack.tag, "BlockEntityTag");
    }
    stack.move("BlockEntityTag", "minecraft:block_entity_data");
    if (const Tree unbreakable = take(stack.tag, "Unbreakable"); bool_or(&unbreakable, false)) {
        Tree component = map();
        stack.hide(component, flags, kHideUnbreakable);
        stack.component("minecraft:unbreakable", std::move(component));
    }
    fix_enchantments(stack, "Enchantments", "minecraft:enchantments", flags & kHideEnchantments);
    if (stack.is("minecraft:enchanted_book"))
        fix_enchantments(stack, "StoredEnchantments", "minecraft:stored_enchantments", flags & kHideAdditional);
    fix_display(stack, flags);
    fix_block_state_predicates(stack, "CanDestroy", "minecraft:can_break", flags, kHideCanDestroy);
    fix_block_state_predicates(stack, "CanPlaceOn", "minecraft:can_place_on", flags, kHideCanPlace);
    fix_attribute_modifiers(stack, flags);
    if (Tree trim = take(stack.tag, "Trim")) {
        stack.hide(trim, flags, kHideUpgrades);
        stack.component("minecraft:trim", std::move(trim));
    }
    if (flags & kHideAdditional) stack.component("minecraft:hide_additional_tooltip", map());

    const auto unless_empty = [&](sv name, sv type) {
        Tree v = take(stack.tag, name);
        if (!is_empty_list(v)) stack.component(type, std::move(v));
    };
    if (stack.is("minecraft:crossbow")) {
        drop(stack.tag, "Charged");
        unless_empty("ChargedProjectiles", "minecraft:charged_projectiles");
    }
    if (stack.is("minecraft:bundle")) unless_empty("Items", "minecraft:bundle_contents");
    if (stack.is("minecraft:filled_map")) fix_map(stack);
    if (among({"minecraft:potion", "minecraft:splash_potion", "minecraft:lingering_potion", "minecraft:tipped_arrow"},
              stack.item))
        fix_potion_contents(stack);
    if (stack.is("minecraft:writable_book"))
        if (Tree pages = fix_book_pages(stack)) {
            Tree content = map();
            set(content, "pages", std::move(pages));
            stack.component("minecraft:writable_book_content", std::move(content));
        }
    if (stack.is("minecraft:written_book")) fix_written_book(stack);
    if (stack.is("minecraft:suspicious_stew")) stack.move("effects", "minecraft:suspicious_stew_effects");
    if (stack.is("minecraft:debug_stick")) stack.move("DebugProperty", "minecraft:debug_stick_state");
    if (among({"minecraft:pufferfish_bucket", "minecraft:salmon_bucket", "minecraft:cod_bucket", "minecraft:tropical_fish_bucket",
               "minecraft:axolotl_bucket", "minecraft:tadpole_bucket"},
              stack.item)) {
        Tree data = map();
        for (const sv name : {"NoAI", "Silent", "NoGravity", "Glowing", "Invulnerable", "Health", "Age", "Variant",
                              "HuntingCooldown", "BucketVariantTag"})
            stack.into(name, data, name);
        if (!is_empty_map(data)) stack.component("minecraft:bucket_entity_data", std::move(data));
    }
    if (stack.is("minecraft:goat_horn")) stack.move("instrument", "minecraft:instrument");
    if (stack.is("minecraft:knowledge_book")) stack.move("Recipes", "minecraft:recipes");
    if (stack.is("minecraft:compass")) fix_lodestone_tracker(stack);
    if (stack.is("minecraft:firework_rocket") || stack.is("minecraft:firework_star")) fix_fireworks(stack);
    if (stack.is("minecraft:player_head"))
        if (const Tree owner = take(stack.tag, "SkullOwner")) stack.component("minecraft:profile", fix_profile(owner));
}

bool valid_player_name(sv name) {
    return name.size() <= 16 &&
           std::ranges::all_of(name, [](char c) { return static_cast<u8>(c) > 32 && static_cast<u8>(c) < 127; });
}

}  // namespace

Tree fix_profile(const Tree& owner) {
    Tree profile = map();
    if (is_text(&owner)) {
        if (valid_player_name(owner.str())) set(profile, "name", text(owner.str()));
        return profile;
    }
    if (const sv name = text_or(get(owner, "Name")); valid_player_name(name)) set(profile, "name", text(name));
    if (const Tree* const id = get(owner, "Id")) set(profile, "id", copy(*id));
    const Tree* const properties = get(owner, "Properties");
    if (!properties || properties->type() != kCompound || properties->size() == 0) return profile;
    Tree all = list();
    for (const Tree::Entry& e : properties->fields()->all()) {
        if (!e.value || e.value.type() != kList || !e.value.items()) continue;
        for (const Tree& one : e.value.items()->all()) {
            Tree property = map();
            set(property, "name", text(e.name()));
            set(property, "value", text(text_or(get(one, "Value"))));
            if (const Tree* const signature = get(one, "Signature"); is_text(signature))
                set(property, "signature", text(signature->str()));
            push(all, std::move(property));
        }
    }
    set(profile, "properties", std::move(all));
    return profile;
}

void item_stack_componentization(Tree& t, const Step&, Said&) {
    const Tree *const id = get(t, "id"), *const count = get(t, "Count");
    if (!is_text(id) || !is_number(count)) return;  // (ItemStackData.read: what is no stack stays as it is)
    Stack stack;
    stack.item = namespaced(id->str());
    const i32 many = int_or(count, 0);
    drop(t, "Count");
    stack.tag = take(t, "tag");
    if (stack.tag.type() != kCompound) stack.tag = map();
    fix_item_stack(stack);
    set(t, "id", text(stack.item));
    set(t, "count", of_int(many));
    if (!is_empty_map(stack.tag)) stack.component("minecraft:custom_data", std::move(stack.tag));
    if (!is_empty_map(stack.components)) set(t, "components", std::move(stack.components));
}

}  // namespace nbt::upgrade
