// SPDX-License-Identifier: GPL-3.0-or-later
// Block entities.
#include <algorithm>
#include <array>

#include "nbt/snbt.hpp"
#include "nbt/upgrade/json.hpp"
#include "nbt/upgrade/steps.hpp"
#include "proto/gen/current.hpp"
#include PROTO_GEN_UPGRADE_HPP

namespace nbt::upgrade {

namespace {

constexpr sv kOminousBanner = "block.minecraft.ominous_banner";

}  // namespace

// OminousBannerRenameFix's and this one's: String.replace in the text as it is written.
void ominous_banner_block_entity_rename(Tree& t, const Step&, Said&) {
    static constexpr sv kWas = R"("translate":"block.minecraft.illager_banner")",
                        kIs = R"("translate":"block.minecraft.ominous_banner")";
    Tree* const name = get(t, "CustomName");
    if (!is_text(name) || name->str().find(kWas) == sv::npos) return;
    std::string s(name->str());
    for (usize at = 0; (at = s.find(kWas, at)) != std::string::npos; at += kIs.size()) s.replace(at, kWas.size(), kIs);
    *name = text(s);
}

void furnace_recipe(Tree& t, const Step&, Said&) {
    const i32 size = int_or(get(t, "RecipesUsedSize"), 0);
    drop(t, "RecipesUsedSize");
    Tree used = map();
    // (Every one of them is asked for, however many a file says there are: there are no more than the tag has entries.)
    const i32 most = static_cast<i32>(std::min<u32>(t.size(), 1u << 20));
    for (i32 i = 0; i < std::min(size, most); ++i) {
        const std::string at = std::to_string(i);
        const Tree location = take(t, "RecipeLocation" + at), amount = take(t, "RecipeAmount" + at);
        if (is_text(&location) && int_or(&amount, 0) > 0) set(used, namespaced(location.str()), of_int(int_or(&amount, 0)));
    }
    set(t, "RecipesUsed", std::move(used));
}

void block_entity_uuid(Tree& t, const Step&, Said&) {
    if (namespaced(text_or(get(t, "id"))) == "minecraft:conduit") {
        uuid_of_pair(t, "target_uuid", "Target");
        return;
    }
    rename(t, "Owner", "SkullOwner", [](Tree& owner) { uuid_of_string(owner, "Id", "Id"); });
}

void jigsaw_properties(Tree& t, const Step&, Said&) {
    // (The jar's own spelling.)
    const Tree name = take(t, "attachement_type"), pool = take(t, "target_pool");
    set(t, "name", text(text_or(&name, "minecraft:empty")));
    set(t, "target", text(text_or(&name, "minecraft:empty")));
    set(t, "pool", text(text_or(&pool, "minecraft:empty")));
}

void filtered_signs(Tree& t, const Step&, Said&) {
    for (const sv name : {"FilteredText1", "FilteredText2", "FilteredText3", "FilteredText4"}) drop(t, name);
}

void brushable_block_fields(Tree& t, const Step&, Said&) {
    rename(t, "loot_table", "LootTable");
    rename(t, "loot_table_seed", "LootTableSeed");
}

// ---------------------------------------------------------------------------- signs

namespace {

constexpr sv kSignFields[] = {"Text1",         "Text2",         "Text3",         "Text4", "FilteredText1",
                              "FilteredText2", "FilteredText3", "FilteredText4", "Color", "GlowingText"};  // FIELDS_TO_DROP

Tree empty_side() {
    Tree lines = list();
    for (int i = 0; i < 4; ++i) push(lines, text(kEmptyText));
    Tree side = map();
    set(side, "messages", std::move(lines));
    set(side, "color", text("black"));
    set(side, "has_glowing_text", of_bool(false));
    return side;
}

}  // namespace

// BlockEntitySignDoubleSidedEditableTextFix
void sign_double_sided_text(Tree& t, const Step&, Said&) {
    static constexpr sv kLines[4] = {"Text1", "Text2", "Text3", "Text4"},
                        kFiltered[4] = {"FilteredText1", "FilteredText2", "FilteredText3", "FilteredText4"};
    Tree front = map(), lines = list();
    std::array<Tree, 4> line, filtered;
    bool any = false;
    for (usize i = 0; i < 4; ++i) {
        line[i] = take(t, kLines[i]);
        if (!line[i]) line[i] = text(kEmptyText);
        filtered[i] = take(t, kFiltered[i]);
        any |= static_cast<bool>(filtered[i]);
        push(lines, copy(line[i]));
    }
    set(front, "messages", std::move(lines));
    Tree color = take(t, "Color"), glowing = take(t, "GlowingText");
    set(front, "color", color ? std::move(color) : text("black"));
    set(front, "has_glowing_text", glowing ? std::move(glowing) : of_bool(false));
    if (any) {
        Tree all = list();
        for (usize i = 0; i < 4; ++i) push(all, filtered[i] ? std::move(filtered[i]) : std::move(line[i]));
        set(front, "filtered_messages", std::move(all));
    }
    set(t, "front_text", std::move(front));
    set(t, "back_text", empty_side());
    set(t, "is_waxed", of_bool(false));
    set(t, "_filtered_correct", of_bool(true));
}

// DropInvalidSignDataFix: of a sign that a snapshot wrote between the two sides and here
void drop_invalid_sign_data(Tree& t, const Step&, Said&) {
    const Tree correct = take(t, "_filtered_correct");
    if (bool_or(&correct, false)) return;
    for (const sv name : {"front_text", "back_text"}) {
        Tree* const side = get(t, name);
        Tree* const filtered = side ? get(*side, "filtered_messages") : nullptr;
        if (!filtered || filtered->type() != kList) continue;
        const std::span<Tree> lines = elements(get(*side, "messages"));
        bool all_same = lines.size() == filtered->size();
        usize i = 0;
        for (Tree& e : elements(*filtered)) {
            if (text_or(&e) == kEmptyText) e = i < lines.size() ? copy(lines[i]) : text(kEmptyText);
            all_same = all_same && same(e, lines[i]);
            ++i;
        }
        if (all_same) drop(*side, "filtered_messages");
    }
    for (const sv name : kSignFields) drop(t, name);
}

void signs_op_flag(Tree& t, const Step&, Said&) { set(t, "allow_op_features", of_bool(true)); }

// ---------------------------------------------------------------------------- the rest, by version

// DecoratedPotFieldRenameFix: the same list, of which the new schema says "sherds"
void decorated_pot_field(Tree& t, const Step&, Said&) { rename(t, "shards", "sherds"); }

void beacon_mob_effect_id(Tree& t, const Step&, Said& said) {
    mob_effect_name(t, "Primary", "primary_effect", said);
    mob_effect_name(t, "Secondary", "secondary_effect", said);
}

void block_entity_block_pos_format(Tree& t, const Step&, Said&) {
    if (namespaced(text_or(get(t, "id"))) == "minecraft:beehive")
        rename(t, "FlowerPos", "flower_pos", fix_block_pos);
    else
        rename(t, "ExitPortal", "exit_portal", fix_block_pos);
}

void beehive_field_rename(Tree& t, const Step&, Said&) {
    rename(t, "Bees", "bees");
    for (Tree& bee : elements(get(t, "bees"))) {
        rename(bee, "EntityData", "entity_data");
        rename(bee, "TicksInHive", "ticks_in_hive");
        rename(bee, "MinOccupationTicks", "min_ticks_in_hive");
    }
}

void banner_pattern_format(Tree& t, const Step&, Said&) {
    static constexpr Rename kPatterns[] = {{"b", "minecraft:base"},
                                           {"bl", "minecraft:square_bottom_left"},
                                           {"br", "minecraft:square_bottom_right"},
                                           {"tl", "minecraft:square_top_left"},
                                           {"tr", "minecraft:square_top_right"},
                                           {"bs", "minecraft:stripe_bottom"},
                                           {"ts", "minecraft:stripe_top"},
                                           {"ls", "minecraft:stripe_left"},
                                           {"rs", "minecraft:stripe_right"},
                                           {"cs", "minecraft:stripe_center"},
                                           {"ms", "minecraft:stripe_middle"},
                                           {"drs", "minecraft:stripe_downright"},
                                           {"dls", "minecraft:stripe_downleft"},
                                           {"ss", "minecraft:small_stripes"},
                                           {"cr", "minecraft:cross"},
                                           {"sc", "minecraft:straight_cross"},
                                           {"bt", "minecraft:triangle_bottom"},
                                           {"tt", "minecraft:triangle_top"},
                                           {"bts", "minecraft:triangles_bottom"},
                                           {"tts", "minecraft:triangles_top"},
                                           {"ld", "minecraft:diagonal_left"},
                                           {"rd", "minecraft:diagonal_up_right"},
                                           {"lud", "minecraft:diagonal_up_left"},
                                           {"rud", "minecraft:diagonal_right"},
                                           {"mc", "minecraft:circle"},
                                           {"mr", "minecraft:rhombus"},
                                           {"vh", "minecraft:half_vertical"},
                                           {"hh", "minecraft:half_horizontal"},
                                           {"vhr", "minecraft:half_vertical_right"},
                                           {"hhb", "minecraft:half_horizontal_bottom"},
                                           {"bo", "minecraft:border"},
                                           {"cbo", "minecraft:curly_border"},
                                           {"gra", "minecraft:gradient"},
                                           {"gru", "minecraft:gradient_up"},
                                           {"bri", "minecraft:bricks"},
                                           {"glb", "minecraft:globe"},
                                           {"cre", "minecraft:creeper"},
                                           {"sku", "minecraft:skull"},
                                           {"flo", "minecraft:flower"},
                                           {"moj", "minecraft:mojang"},
                                           {"pig", "minecraft:piglin"}};
    rename(t, "Patterns", "patterns", [](Tree& patterns) {
        for (Tree& layer : elements(patterns)) {
            rename(layer, "Pattern", "pattern", [](Tree& pattern) {
                for (const Rename& p : kPatterns)
                    if (text_or(&pattern) == p.from) {
                        pattern = text(p.to);
                        return;
                    }
            });
            const Tree color = take(layer, "Color");
            set(layer, "color", text(dye_color(int_or(&color, 0))));
        }
    });
}

void player_head_block_profile(Tree& t, const Step&, Said&) {
    const Tree owner = take(t, "SkullOwner"), extra = take(t, "ExtraType");
    if (owner || extra) set(t, "profile", fix_profile(owner ? owner : extra));
}

// BannerEntityCustomNameToOverrideComponentFix
void banner_custom_name_to_override(Tree& t, const Step&, Said&) {
    if (translation_of(get(t, "CustomName")) != kOminousBanner) return;
    Tree components = map();
    set(components, "minecraft:item_name", take(t, "CustomName"));
    set(components, "minecraft:hide_additional_tooltip", map());
    set(t, "components", std::move(components));
}

void trial_spawner_config(Tree& t, const Step&, Said&) {
    Tree config = map();
    for (const sv name :
         {"spawn_range", "total_mobs", "simultaneous_mobs", "total_mobs_added_per_player", "simultaneous_mobs_added_per_player",
          "ticks_between_spawn", "spawn_potentials", "loot_tables_to_eject", "items_to_drop_when_ominous"})
        set(config, name, take(t, name));
    if (!is_empty_map(config)) set(t, "normal_config", std::move(config));
}

void remove_empty_item_in_brushable_block(Tree& t, const Step&, Said&) {
    const Tree* const item = get(t, "item");
    if (!item) return;
    if (namespaced(text_or(get(*item, "id"), "minecraft:air")) == "minecraft:air" || int_or(get(*item, "count"), 0) == 0)
        drop(t, "item");
}

void jukebox_ticks_since_song_started(Tree& t, const Step&, Said&) {
    const Tree now = take(t, "TickCount"), start = take(t, "RecordStartTick");
    drop(t, "IsPlaying");
    if (const i64 ticks = java_sub(long_or(&now, 0), long_or(&start, 0)); ticks > 0)
        set(t, "ticks_since_song_started", of_long(ticks));
}

void ominous_banner_block_rarity(Tree& t, const Step&, Said&) {
    if (Tree* const components = get(t, "components")) ominous_banner_rarity(*components);
}

// TrialSpawnerConfigInRegistryFix: what a spawner of the jar's chambers had written out is one of the jar's configs by its name.
void trial_spawner_config_in_registry(Tree& t, const Step&, Said&) {
    Tree *const normal = get(t, "normal_config"), *const ominous = get(t, "ominous_config");
    if (!normal || !ominous || normal->type() != kCompound || ominous->type() != kCompound) return;
    const auto parsed = [](sv snbt) {
        base::ByteBuf bytes;
        SnbtError err;
        Doc doc;
        usize weighs = 0;
        if (!read_snbt_fully(snbt, bytes, err) || doc.parse({bytes.data, bytes.len}, Form::kNameless, kTrusted) != Error::kNone)
            return Tree();
        return Tree(doc.root(), weighs);
    };
    for (const auto& trial : proto::gen::upgrade::kTrials) {
        const Tree wanted = parsed(trial.normal);
        if (!same(*normal, wanted)) continue;
        // The ominous one as it is, laid over the other, and that without what is the default (removeDefaults).
        Tree over = parsed(trial.ominous);
        bool found = same(*ominous, over);
        if (!found && over.fields()) {
            Tree merged = copy(wanted);
            for (Tree::Entry& e : over.own_fields().all())
                if (e.value) set(merged, e.name(), std::move(e.value));
            found = same(*ominous, merged);
            static constexpr struct {
                sv name;
                float is;
            } kDefaults[] = {{"spawn_range", 4},
                             {"total_mobs", 6},
                             {"simultaneous_mobs", 2},
                             {"total_mobs_added_per_player", 2},
                             {"simultaneous_mobs_added_per_player", 1},
                             {"ticks_between_spawn", 40}};
            for (const auto& d : kDefaults)
                if (float_or(get(merged, d.name), 0) == d.is) drop(merged, d.name);
            found = found || same(*ominous, merged);
        }
        if (!found) continue;
        *normal = text(std::string(trial.name) + "/normal");
        *ominous = text(std::string(trial.name) + "/ominous");
        return;
    }
}

void container_lock_predicate(Tree& t, const Step&, Said&) {
    rename(t, "Lock", "lock", [](Tree& lock) { lock = fix_lock(lock); });
}

void invalid_block_entity_lock(Tree& t, const Step&, Said&) {
    if (const Tree* const lock = get(t, "lock"); lock && is_broken_lock(*lock)) drop(t, "lock");
}

void block_entity_furnace_burn_time(Tree& t, const Step&, Said&) {
    rename(t, "CookTime", "cooking_time_spent");
    rename(t, "CookTimeTotal", "cooking_total_time");
    rename(t, "BurnTime", "lit_time_remaining");
    if (const Tree* const lit = get(t, "lit_time_remaining")) set(t, "lit_total_time", copy(*lit));
}

void pot_decorations_block_entity(Tree& t, const Step&, Said&) {
    if (!get(t, "sherds")) set(t, "sherds", list());
    unpack_pot(*get(t, "sherds"));
}

}  // namespace nbt::upgrade
