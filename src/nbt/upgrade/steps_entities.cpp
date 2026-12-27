// SPDX-License-Identifier: GPL-3.0-or-later
// Entities, and what is only in them: trades, particles, a spawner's list.
#include <algorithm>
#include <charconv>
#include <cmath>

#include "nbt/snbt.hpp"
#include "nbt/upgrade/steps.hpp"

namespace nbt::upgrade {

// ---------------------------------------------------------------------------- AbstractUUIDFix

namespace {

Tree of_uuid(i64 most, i64 least) {
    return of_ints(
        {static_cast<i32>(most >> 32), static_cast<i32>(most), static_cast<i32>(least >> 32), static_cast<i32>(least)});
}

// UUID.fromString: five numbers in hexadecimal with "-" between them, each cut to the bits it has.
bool parse_uuid(sv s, i64& most, i64& least) {
    u64 part[5];
    if (s.size() > 36) return false;
    const char *p = s.data(), *const end = p + s.size();
    for (int i = 0; i < 5; ++i) {
        const auto [to, err] = std::from_chars(p, end, part[i], 16);
        if (err != std::errc() || (i < 4 ? to == end || *to != '-' : to != end)) return false;
        p = to + 1;
    }
    most = static_cast<i64>((part[0] & 0xFFFFFFFF) << 32 | (part[1] & 0xFFFF) << 16 | (part[2] & 0xFFFF));
    least = static_cast<i64>((part[3] & 0xFFFF) << 48 | (part[4] & 0xFFFFFFFFFFFF));
    return true;
}

}  // namespace

bool uuid_of_longs(Tree& t, sv most, sv least, sv to) {
    const i64 m = long_or(get(t, most), 0), l = long_or(get(t, least), 0);
    if (m == 0 || l == 0) return false;
    drop(t, most);
    drop(t, least);
    set(t, to, of_uuid(m, l));
    return true;
}

bool uuid_of_pair(Tree& t, sv from, sv to) {
    const Tree* const pair = get(t, from);
    if (!pair) return false;
    const i64 m = long_or(get(*pair, "M"), 0), l = long_or(get(*pair, "L"), 0);
    if (m == 0 || l == 0) return false;
    drop(t, from);
    set(t, to, of_uuid(m, l));
    return true;
}

bool uuid_of_string(Tree& t, sv from, sv to) {
    const Tree* const was = get(t, from);
    i64 m = 0, l = 0;
    if (!is_text(was) || !parse_uuid(was->str(), m, l)) return false;
    drop(t, from);
    set(t, to, of_uuid(m, l));
    return true;
}

// ---------------------------------------------------------------------------- 1.14 .. 1.16

namespace {

// VillagerRebuildLevelAndXpFix.getMinXpPerLevel
i32 xp_of_level(i32 level) {
    static constexpr i32 kThresholds[5] = {0, 10, 50, 100, 150};
    return kThresholds[std::clamp(java_sub(level, 1), 0, 4)];
}

i32 villager_level(const Tree& t, i32 other) {
    const Tree* const data = get(t, "VillagerData");
    return int_or(data ? get(*data, "level") : nullptr, other);
}

}  // namespace

void villager_rebuild_level_and_xp(Tree& t, const Step&, Said&) {
    i32 level = villager_level(t, 0);
    if (level == 0 || level == 1) {
        const Tree* const offers = get(t, "Offers");
        const Tree* const recipes = offers ? get(*offers, "Recipes") : nullptr;
        const i32 count = recipes && recipes->type() == kList ? static_cast<i32>(std::min(recipes->size(), 1000u)) : 0;
        level = std::clamp(count / 2, 1, 5);  // (TRADES_PER_LEVEL)
        if (level > 1)
            if (Tree* const data = get(t, "VillagerData")) set(*data, "level", of_int(level));
    }
    if (!is_number(get(t, "Xp"))) set(t, "Xp", of_int(xp_of_level(level)));
}

void zombie_villager_rebuild_xp(Tree& t, const Step&, Said&) {
    if (!is_number(get(t, "Xp"))) set(t, "Xp", of_int(xp_of_level(villager_level(t, 1))));
}

void remove_golem_gossip(Tree& t, const Step&, Said&) {
    Tree* const gossips = get(t, "Gossips");
    if (!gossips || gossips->type() != kList) return;
    Tree kept = list();
    for (Tree& e : elements(*gossips))
        if (text_or(get(e, "Type")) != "golem") push(kept, std::move(e));
    *gossips = std::move(kept);
}

void memory_expiry_data(Tree& t, const Step&, Said&) {
    Tree* const brain = get(t, "Brain");
    Tree* const memories = brain ? get(*brain, "memories") : nullptr;
    if (!memories || memories->type() != kCompound || !memories->fields()) return;
    for (Tree::Entry& e : memories->own_fields().all()) {
        if (!e.value) continue;
        Tree wrapped = map();
        set(wrapped, "value", std::move(e.value));
        e.value = std::move(wrapped);
    }
}

void entity_projectile_owner(Tree& t, const Step&, Said&) {
    const std::string id = namespaced(text_or(get(t, "id")));
    // setUUID, of which nothing comes where either half is nought; the old names go all the same.
    const auto owner = [&](const Tree* of, sv most, sv least) {
        const i64 m = long_or(of ? get(*of, most) : nullptr, 0), l = long_or(of ? get(*of, least) : nullptr, 0);
        if (m != 0 && l != 0) set(t, "OwnerUUID", of_uuid(m, l));
    };
    if (id == "minecraft:llama_spit") {
        const Tree was = take(t, "Owner");
        owner(&was, "OwnerUUIDMost", "OwnerUUIDLeast");
    } else if (id == "minecraft:arrow" || id == "minecraft:spectral_arrow" || id == "minecraft:trident") {
        owner(&t, "OwnerUUIDMost", "OwnerUUIDLeast");
        drop(t, "OwnerUUIDMost");
        drop(t, "OwnerUUIDLeast");
    } else {
        const Tree was = take(t, "owner");
        owner(&was, "M", "L");
    }
}

// NamedEntityConvertUncheckedFix ("SplashPotionItemFieldRenameFix"): the same item, of which the new schema says "Item".
void potion_item_field(Tree& t, const Step&, Said&) { rename(t, "Potion", "Item"); }

namespace {

constexpr sv kTameable[] = {"minecraft:donkey",         "minecraft:horse",        "minecraft:llama",        "minecraft:mule",
                            "minecraft:skeleton_horse", "minecraft:trader_llama", "minecraft:zombie_horse", "minecraft:cat",
                            "minecraft:parrot",         "minecraft:wolf"};
constexpr sv kAnimals[] = {"minecraft:bee",        "minecraft:chicken", "minecraft:cow",   "minecraft:fox",
                           "minecraft:mooshroom",  "minecraft:ocelot",  "minecraft:panda", "minecraft:pig",
                           "minecraft:polar_bear", "minecraft:rabbit",  "minecraft:sheep", "minecraft:turtle",
                           "minecraft:hoglin"};
constexpr sv kMobs[] = {"minecraft:bat",
                        "minecraft:blaze",
                        "minecraft:cave_spider",
                        "minecraft:cod",
                        "minecraft:creeper",
                        "minecraft:dolphin",
                        "minecraft:drowned",
                        "minecraft:elder_guardian",
                        "minecraft:ender_dragon",
                        "minecraft:enderman",
                        "minecraft:endermite",
                        "minecraft:evoker",
                        "minecraft:ghast",
                        "minecraft:giant",
                        "minecraft:guardian",
                        "minecraft:husk",
                        "minecraft:illusioner",
                        "minecraft:magma_cube",
                        "minecraft:pufferfish",
                        "minecraft:zombified_piglin",
                        "minecraft:salmon",
                        "minecraft:shulker",
                        "minecraft:silverfish",
                        "minecraft:skeleton",
                        "minecraft:slime",
                        "minecraft:snow_golem",
                        "minecraft:spider",
                        "minecraft:squid",
                        "minecraft:stray",
                        "minecraft:tropical_fish",
                        "minecraft:vex",
                        "minecraft:villager",
                        "minecraft:iron_golem",
                        "minecraft:vindicator",
                        "minecraft:pillager",
                        "minecraft:wandering_trader",
                        "minecraft:witch",
                        "minecraft:wither",
                        "minecraft:wither_skeleton",
                        "minecraft:zombie",
                        "minecraft:zombie_villager",
                        "minecraft:phantom",
                        "minecraft:ravager",
                        "minecraft:piglin"};
constexpr sv kProjectiles[] = {"minecraft:arrow",       "minecraft:dragon_fireball",   "minecraft:firework_rocket",
                               "minecraft:fireball",    "minecraft:llama_spit",        "minecraft:small_fireball",
                               "minecraft:snowball",    "minecraft:spectral_arrow",    "minecraft:egg",
                               "minecraft:ender_pearl", "minecraft:experience_bottle", "minecraft:potion",
                               "minecraft:trident",     "minecraft:wither_skull"};

bool among(std::span<const sv> all, sv id) { return std::ranges::find(all, id) != all.end(); }

// EntityUUIDFix.updateLivingEntity, updateMob
void living_uuids(Tree& t) {
    for (Tree& attribute : elements(get(t, "Attributes")))
        for (Tree& modifier : elements(get(attribute, "Modifiers"))) uuid_of_longs(modifier, "UUIDMost", "UUIDLeast", "UUID");
}
void mob_uuids(Tree& t) {
    living_uuids(t);
    if (Tree* const leash = get(t, "Leash")) uuid_of_longs(*leash, "UUIDMost", "UUIDLeast", "UUID");
}

}  // namespace

void entity_uuid(Tree& t, const Step&, Said&) {
    uuid_of_longs(t, "UUIDMost", "UUIDLeast", "UUID");
    const std::string id = namespaced(text_or(get(t, "id")));
    const bool tameable = among(kTameable, id);
    if (tameable || among(kAnimals, id)) {
        mob_uuids(t);
        uuid_of_longs(t, "LoveCauseMost", "LoveCauseLeast", "LoveCause");
        if (tameable) uuid_of_string(t, "OwnerUUID", "Owner");
    } else if (among(kMobs, id)) {
        mob_uuids(t);
    } else if (id == "minecraft:armor_stand") {
        living_uuids(t);
    } else if (among(kProjectiles, id)) {
        rename(t, "OwnerUUID", "Owner");
    }
    if (id == "minecraft:bee" || id == "minecraft:zombified_piglin") {
        uuid_of_string(t, "HurtBy", "HurtBy");
    } else if (id == "minecraft:fox") {
        rename(t, "TrustedUUIDs", "Trusted", [](Tree& trusted) {
            for (Tree& e : elements(trusted)) {
                const i64 m = long_or(get(e, "M"), 0), l = long_or(get(e, "L"), 0);
                if (m != 0 && l != 0) e = of_uuid(m, l);
            }
        });
    } else if (id == "minecraft:item") {
        uuid_of_pair(t, "Owner", "Owner");
        uuid_of_pair(t, "Thrower", "Thrower");
    } else if (id == "minecraft:shulker_bullet") {
        uuid_of_pair(t, "Owner", "Owner");
        uuid_of_pair(t, "Target", "Target");
    } else if (id == "minecraft:area_effect_cloud" || id == "minecraft:evoker_fangs") {
        uuid_of_longs(t, "OwnerUUIDMost", "OwnerUUIDLeast", "Owner");
    } else if (id == "minecraft:zombie_villager") {
        uuid_of_longs(t, "ConversionPlayerMost", "ConversionPlayerLeast", "ConversionPlayer");
    } else if (id == "minecraft:piglin") {
        Tree* const brain = get(t, "Brain");
        Tree* const memories = brain ? get(*brain, "memories") : nullptr;
        if (Tree* const angry = memories ? get(*memories, "minecraft:angry_at") : nullptr)
            uuid_of_string(*angry, "value", "value");
    }
}

void gossip_uuid(Tree& t, const Step&, Said&) {
    for (Tree& e : elements(get(t, "Gossips"))) uuid_of_longs(e, "TargetMost", "TargetLeast", "Target");
}

// AttributesRenameLegacy, "(Entity)". (At 2523 the names are looked up as they stand - createRenamerNoNamespace -, which
// rename_name does with each of them too: every one has a capital or a blank in it, and is no identifier.)
void attributes_rename_legacy(Tree& t, const Step& step, Said& said) {
    for (Tree& e : elements(get(t, "Attributes")))
        if (Tree* const name = get(e, "Name")) rename_name(*name, step, said);
}

void strider_gravity(Tree& t, const Step&, Said&) {
    if (bool_or(get(t, "NoGravity"), false)) set(t, "NoGravity", of_bool(false));
}

void villager_follow_range(Tree& t, const Step&, Said&) {
    for (Tree& e : elements(get(t, "Attributes")))
        if (text_or(get(e, "Name")) == "generic.follow_range" && double_or(get(e, "Base"), 0) == 16.0)
            set(e, "Base", of_double(48.0));
}

void entity_shulker_rotation(Tree& t, const Step&, Said&) {
    Tree* const rotation = get(t, "Rotation");
    if (!rotation || elements(*rotation).empty()) return;
    Tree to = list();
    bool first = true;
    for (const Tree& e : elements(*rotation)) {
        const double turn = double_or(&e, 180.0);
        push(to, of_double(first ? turn - 180.0 : turn));
        first = false;
    }
    *rotation = std::move(to);
}

void abstract_arrow_pickup(Tree& t, const Step&, Said&) {
    if (get(t, "pickup")) return;
    const bool from_player = bool_or(get(t, "player"), true);
    set(t, "pickup", of_byte(from_player ? 1 : 0));
    drop(t, "player");
}

// ---------------------------------------------------------------------------- 1.18 .. 1.20.4

void spawner_data(Tree& t, const Step&, Said&) {
    const auto is_entity = [&](const Tree& e) {
        const Tree* const id = get(e, "id");
        return is_text(id) && !is_aside(e) && has_entity(namespaced(id->str()), key_of(2831));
    };
    if (Tree* const data = get(t, "SpawnData"); data && is_entity(*data)) {
        Tree to = map();
        set(to, "entity", std::move(*data));
        *data = std::move(to);
    }
    Tree* const potentials = get(t, "SpawnPotentials");
    if (!potentials || potentials->type() != kList) return;
    for (const Tree& e : elements(*potentials))
        if (const Tree* const entity = get(e, "Entity"); !entity || !is_entity(*entity)) return;
    for (Tree& e : elements(*potentials)) {
        const Tree weight = take(e, "Weight");
        rename(e, "Entity", "entity");  // (what else stood beside it goes along: "newInnerRemainder")
        Tree to = map();
        set(to, "data", std::move(e));
        set(to, "weight", of_int(int_or(&weight, 1)));
        e = std::move(to);
    }
}

namespace {

// EntityVariantFix.updateAndRename: the old name stays beside the new one, and is read by nobody.
void variant(Tree& t, sv from, std::span<const sv> names, sv other) {
    const Tree* const was = get(t, from);
    if (!was) return;
    if (!is_number(was)) return set(t, "variant", copy(*was));
    const i32 id = int_or(was, 0);
    if (const sv name = id >= 0 && static_cast<usize>(id) < names.size() ? names[static_cast<usize>(id)] : other; !name.empty())
        set(t, "variant", text(name));
}

}  // namespace

void cat_variant(Tree& t, const Step&, Said&) {
    static constexpr sv kCats[] = {"minecraft:tabby",   "minecraft:black",  "minecraft:red",      "minecraft:siamese",
                                   "minecraft:british", "minecraft:calico", "minecraft:persian",  "minecraft:ragdoll",
                                   "minecraft:white",   "minecraft:jellie", "minecraft:all_black"};
    variant(t, "CatType", kCats, "minecraft:tabby");  // (defaultReturnValue)
}

void frog_variant(Tree& t, const Step&, Said&) {
    static constexpr sv kFrogs[] = {"minecraft:temperate", "minecraft:warm", "minecraft:cold"};
    variant(t, "Variant", kFrogs, {});  // (which has none: vanilla writes a string that is null)
}

void painting_fields(Tree& t, const Step&, Said&) {
    rename(t, "Motive", "variant");
    rename(t, "Facing", "facing");
}

void entity_goat_missing_state(Tree& t, const Step&, Said&) {
    set(t, "HasLeftHorn", of_bool(true));
    set(t, "HasRightHorn", of_bool(true));
}

void cat_variant_rename(Tree& t, const Step&, Said&) {
    fix_string(get(t, "variant"), [](sv v) { return v == "minecraft:british" ? sv("minecraft:british_shorthair") : v; });
}

void fix_effect_durations(Tree* effects) {
    for (Tree& e : elements(effects))
        if (Tree* const factor = get(e, "FactorCalculationData"); factor && factor->type() == kCompound) {
            const Tree changed = take(*factor, "effect_changed_timestamp");
            set(*factor, "ticks_active", of_int(java_sub(int_or(&changed, -1), int_or(get(e, "Duration"), -1))));
        }
}

void entity_effect_duration(Tree& t, const Step&, Said&) {
    for (const sv name : {"Effects", "ActiveEffects", "CustomPotionEffects"}) fix_effect_durations(get(t, name));
}

// MobEffectIdFix.updateMobEffectIdField
bool mob_effect_name(Tree& t, sv from, sv to, Said& said) {
    static constexpr sv kEffects[] = {
        "minecraft:speed",           "minecraft:slowness",       "minecraft:haste",          "minecraft:mining_fatigue",
        "minecraft:strength",        "minecraft:instant_health", "minecraft:instant_damage", "minecraft:jump_boost",
        "minecraft:nausea",          "minecraft:regeneration",   "minecraft:resistance",     "minecraft:fire_resistance",
        "minecraft:water_breathing", "minecraft:invisibility",   "minecraft:blindness",      "minecraft:night_vision",
        "minecraft:hunger",          "minecraft:weakness",       "minecraft:poison",         "minecraft:wither",
        "minecraft:health_boost",    "minecraft:absorption",     "minecraft:saturation",     "minecraft:glowing",
        "minecraft:levitation",      "minecraft:luck",           "minecraft:unluck",         "minecraft:slow_falling",
        "minecraft:conduit_power",   "minecraft:dolphins_grace", "minecraft:bad_omen",       "minecraft:hero_of_the_village",
        "minecraft:darkness"};
    const Tree was = take(t, from);
    if (!is_number(&was)) return false;
    const i32 id = int_or(&was, 0);
    if (id < 1 || id > static_cast<i32>(std::size(kEffects))) {
        if (id > 0) said.add(Said::Kind::kEffect, std::to_string(id));
        return false;
    }
    set(t, to, text(kEffects[id - 1]));
    return true;
}

namespace {

void mob_effect(Tree& t, Said& said) {  // updateMobEffectInstance
    mob_effect_name(t, "Id", "id", said);
    rename(t, "Ambient", "ambient");
    rename(t, "Amplifier", "amplifier");
    rename(t, "Duration", "duration");
    rename(t, "ShowParticles", "show_particles");
    rename(t, "ShowIcon", "show_icon");
    rename(t, "HiddenEffect", "hidden_effect", [&](Tree& hidden) { mob_effect(hidden, said); });
}

}  // namespace

void update_mob_effect_list(Tree& t, sv from, sv to, Said& said) {
    Tree all = take(t, from);
    if (all.type() != kList) return;
    for (Tree& e : elements(all)) mob_effect(e, said);
    set(t, to, std::move(all));
}

void entity_mob_effect_id(Tree& t, const Step&, Said& said) {
    const std::string id = namespaced(text_or(get(t, "id")));
    if (id == "minecraft:mooshroom") {
        Tree entry = map();
        if (Tree* const effect = get(t, "EffectId")) {
            set(entry, "EffectId", copy(*effect));
            mob_effect_name(entry, "EffectId", "id", said);
        }
        if (Tree* const duration = get(t, "EffectDuration")) set(entry, "duration", copy(*duration));
        if (!is_empty_map(entry)) {
            Tree effects = list();
            push(effects, std::move(entry));
            set(t, "stew_effects", std::move(effects));
        }
        drop(t, "EffectId");
        drop(t, "EffectDuration");
    } else if (id == "minecraft:arrow") {
        update_mob_effect_list(t, "CustomPotionEffects", "custom_potion_effects", said);
    } else if (id == "minecraft:area_effect_cloud") {
        update_mob_effect_list(t, "Effects", "effects", said);
    }
    update_mob_effect_list(t, "ActiveEffects", "active_effects", said);
}

void primed_tnt_block_state(Tree& t, const Step&, Said&) {
    Tree state = map();
    set(state, "Name", text("minecraft:tnt"));
    set(t, "block_state", std::move(state));
    if (const Tree* const fuse = get(t, "Fuse")) set(t, "fuse", copy(*fuse));
}

void fix_projectile_stored_item(Tree& t, const Step&, Said&) {
    const std::string id = namespaced(text_or(get(t, "id")));
    if (id == "minecraft:trident")
        return rename(t, "Trident", "item");  // (castUnchecked: the same item under the new schema's name)
    Tree stack = map();
    if (id == "minecraft:spectral_arrow")
        set(stack, "id", text(id));
    else
        set(stack, "id",
            text(text_or(get(t, "Potion"), "minecraft:empty") == "minecraft:empty" ? "minecraft:arrow"
                                                                                   : "minecraft:tipped_arrow"));
    set(stack, "Count", of_int(1));
    set(t, "item", std::move(stack));
}

// ---------------------------------------------------------------------------- 1.20.5 .. 1.21.4

void horse_body_armor_item(Tree& t, const Step&, Said&) {
    const bool horse = namespaced(text_or(get(t, "id"))) == "minecraft:horse";
    Tree armor = take(t, horse ? "ArmorItem" : "DecorItem");
    if (!armor) return;
    if (horse) {  // ("clearArmorItems": what it wore was there as well, as armor on its chest)
        if (const std::span<Tree> items = elements(get(t, "ArmorItems")); items.size() > 2) items[2] = map();
        if (const std::span<Tree> chances = elements(get(t, "ArmorDropChances")); chances.size() > 2)
            chances[2] = of_float(0.085f);
    }
    set(t, "body_armor_item", std::move(armor));
    set(t, "body_armor_drop_chance", of_float(2));
}

void chested_horses_inventory_zero_indexing(Tree& t, const Step&, Said&) {
    for (Tree& e : elements(get(t, "Items")))
        if (Tree* const slot = get(e, "Slot")) *slot = of_byte(static_cast<i8>(java_sub(int_or(slot, 2), 2)));
}

void fix_wolf_health(Tree& t, const Step&, Said&) {
    bool adjusted = false;
    for (Tree& e : elements(get(t, "Attributes")))
        if (namespaced(text_or(get(e, "Name"))) == "minecraft:generic.max_health")
            if (Tree* const base = get(e, "Base"); base && double_or(base, 0) == 20.0) {
                *base = of_double(40.0);
                adjusted = true;
            }
    if (!adjusted) return;
    if (Tree* const health = get(t, "Health")) *health = of_float(float_or(health, 0) * 2);
}

void entity_block_pos_format(Tree& t, const Step&, Said&) {
    static constexpr struct {
        sv id, from, to;
    } kFields[] = {
        {"minecraft:bee", "HivePos", "hive_pos"},
        {"minecraft:bee", "FlowerPos", "flower_pos"},
        {"minecraft:end_crystal", "BeamTarget", "beam_target"},
        {"minecraft:wandering_trader", "WanderTarget", "wander_target"},
        {"minecraft:witch", "PatrolTarget", "patrol_target"},
        {"minecraft:ravager", "PatrolTarget", "patrol_target"},
        {"minecraft:pillager", "PatrolTarget", "patrol_target"},
        {"minecraft:illusioner", "PatrolTarget", "patrol_target"},
        {"minecraft:evoker", "PatrolTarget", "patrol_target"},
        {"minecraft:vindicator", "PatrolTarget", "patrol_target"},
    };
    const std::string id = namespaced(text_or(get(t, "id")));
    for (const auto& f : kFields)
        if (f.id == id) rename(t, f.from, f.to, fix_block_pos);
    rename(t, "Leash", "leash", fix_block_pos);
}

void tipped_arrow_potion_to_item(Tree& t, const Step&, Said&) {
    Tree potion = take(t, "Potion"), effects = take(t, "custom_potion_effects"), color = take(t, "Color");
    if (!potion && !effects && !color) return;
    Tree* const item = get(t, "item");
    if (!item || item->type() != kCompound) return;
    if (!get(*item, "tag")) set(*item, "tag", map());
    Tree& tag = *get(*item, "tag");
    set(tag, "Potion", std::move(potion));
    set(tag, "custom_potion_effects", std::move(effects));
    set(tag, "CustomPotionColor", std::move(color));
}

// ---- ParticleUnflatteningFix

namespace {

// com.mojang.brigadier.StringReader, as far as the fix reads with it.
struct Words {
    sv s;
    usize at = 0;
    bool ok = true;
    bool ends() const { return at >= s.size(); }
    char peek() const { return ends() ? '\0' : s[at]; }
    void skip_blanks() {
        while (!ends() && (static_cast<u8>(s[at]) <= ' ')) ++at;
    }
    void expect(char c) {
        if (peek() == c && !ends())
            ++at;
        else
            ok = false;
    }
    // readUnquotedString, readString (of a value in quotes: what is between them)
    std::string word() {
        const auto allowed = [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-' ||
                   c == '.' || c == '+';
        };
        std::string to;
        if (peek() == '"' || peek() == '\'') {
            const char quote = s[at++];
            for (; !ends() && s[at] != quote; ++at) {
                if (s[at] == '\\' && at + 1 < s.size()) ++at;
                to += s[at];
            }
            expect(quote);
            return to;
        }
        while (!ends() && allowed(s[at])) to += s[at++];
        return to;
    }
    double number() {
        const usize from = at;
        while (!ends() && ((s[at] >= '0' && s[at] <= '9') || s[at] == '.' || s[at] == '-')) ++at;
        double v = 0;
        const sv digits = s.substr(from, at - from);
        const auto [to, err] = std::from_chars(digits.data(), digits.data() + digits.size(), v);
        if (err != std::errc() || to != digits.data() + digits.size()) ok = false;
        return v;
    }
    float real() { return static_cast<float>(std::clamp(number(), -3.4e38, 3.4e38)); }
    i32 whole() {
        const double v = number();
        if (v != static_cast<double>(static_cast<i64>(std::clamp(v, -4e9, 4e9))) || v < INT32_MIN || v > INT32_MAX)
            return ok = false, 0;
        return static_cast<i32>(v);
    }
    Tree vector() {
        Tree to = list();
        for (int i = 0; i < 3; ++i) {
            if (i) expect(' ');
            push(to, of_float(real()));
        }
        return to;
    }
};

i32 floor_of(float v) { return static_cast<i32>(std::clamp(std::floor(static_cast<double>(v)), -2147483648.0, 2147483647.0)); }

}  // namespace

void particle_unflattening(Tree& t, const Step&, Said&) {
    if (!is_text(&t)) return;
    const std::string whole(t.str());
    const usize blank = whole.find(' ');
    const std::string id = namespaced(sv(whole).substr(0, blank));
    Tree to = map();
    set(to, "type", text(id));
    const sv rest = blank == std::string::npos ? sv() : sv(whole).substr(blank + 1);
    if (blank == std::string::npos) {
        // (parts.length <= 1)
    } else if (id == "minecraft:item") {
        Tree stack = map();
        set(stack, "Count", of_int(1));
        const usize brace = rest.find('{');
        set(stack, "id", text(rest.substr(0, brace)));
        if (brace != sv::npos) {
            SnbtError err;
            Doc doc;
            base::ByteBuf payload;
            if (read_snbt_fully(rest.substr(brace), payload, err) &&
                doc.parse({payload.data, payload.len}, Form::kNameless, kTrusted) == Error::kNone &&
                doc.root().type == kCompound) {
                usize weighs = 0;
                set(stack, "tag", Tree(doc.root(), weighs));
            }
        }
        set(to, "item", std::move(stack));
    } else if (id == "minecraft:block" || id == "minecraft:block_marker" || id == "minecraft:falling_dust" ||
               id == "minecraft:dust_pillar") {
        Tree state = map();
        const usize bracket = rest.find('[');
        set(state, "Name", text(namespaced(rest.substr(0, bracket))));
        if (bracket != sv::npos) {
            Words in{rest.substr(bracket)};
            in.expect('[');
            in.skip_blanks();
            Tree properties = map();
            while (in.ok && !in.ends() && in.peek() != ']') {
                in.skip_blanks();
                const std::string name = in.word();
                in.skip_blanks();
                in.expect('=');
                in.skip_blanks();
                const std::string value = in.word();
                in.skip_blanks();
                if (name.size() <= kMaxStringBytes) set(properties, name, text(value));
                if (in.ends()) break;
                if (in.peek() != ',') break;
                ++in.at;
            }
            in.expect(']');
            if (in.ok && !is_empty_map(properties)) set(state, "Properties", std::move(properties));
        }
        set(to, "block_state", std::move(state));
    } else {
        Words in{rest};
        if (id == "minecraft:dust") {
            Tree color = in.vector();
            in.expect(' ');
            const float scale = in.real();
            if (in.ok) set(to, "color", std::move(color)), set(to, "scale", of_float(scale));
        } else if (id == "minecraft:dust_color_transition") {
            Tree from = in.vector();
            in.expect(' ');
            const float scale = in.real();
            in.expect(' ');
            Tree into = in.vector();
            if (in.ok) {
                set(to, "from_color", std::move(from));
                set(to, "to_color", std::move(into));
                set(to, "scale", of_float(scale));
            }
        } else if (id == "minecraft:sculk_charge") {
            const float roll = in.real();
            if (in.ok) set(to, "roll", of_float(roll));
        } else if (id == "minecraft:vibration") {
            float at[3];
            for (float& v : at) v = in.real(), in.expect(' ');
            const i32 arrival = in.whole();
            if (in.ok) {
                Tree destination = map();
                set(destination, "type", text("minecraft:block"));
                set(destination, "pos", of_ints({floor_of(at[0]), floor_of(at[1]), floor_of(at[2])}));
                set(to, "destination", std::move(destination));
                set(to, "arrival_in_ticks", of_int(arrival));
            }
        } else if (id == "minecraft:shriek") {
            const i32 delay = in.whole();
            if (in.ok) set(to, "delay", of_int(delay));
        }
    }
    t = std::move(to);
}

void area_effect_cloud_potion(Tree& t, const Step&, Said&) {
    Tree color = take(t, "Color"), effects = take(t, "effects"), potion = take(t, "Potion");
    if (!color && !effects && !potion) return;
    Tree contents = map();
    set(contents, "custom_color", std::move(color));
    set(contents, "custom_effects", std::move(effects));
    set(contents, "potion", std::move(potion));
    set(t, "potion_contents", std::move(contents));
}

void empty_item_in_villager_trade(Tree& t, const Step&, Said&) {
    const Tree* const second = get(t, "buyB");
    if (!second) return;
    if (namespaced(text_or(get(*second, "id"), "minecraft:air")) == "minecraft:air" || int_or(get(*second, "count"), 0) == 0)
        drop(t, "buyB");
}

void entity_attribute_modifier_id(Tree& t, const Step&, Said&) {
    rename(t, "Attributes", "attributes", [](Tree& attributes) {
        for (Tree& a : elements(attributes)) {
            rename(a, "Name", "id");
            rename(a, "Base", "base");
            rename(a, "Modifiers", "modifiers", [](Tree& modifiers) {
                for (Tree& m : elements(modifiers)) {
                    rename(m, "UUID", "uuid");
                    rename(m, "Name", "name");
                    rename(m, "Amount", "amount");
                    rename(m, "Operation", "operation", [](Tree& operation) {
                        const i32 id = int_or(&operation, 0);
                        operation = text(id == 0   ? "add_value"
                                         : id == 1 ? "add_multiplied_base"
                                         : id == 2 ? "add_multiplied_total"
                                                   : "invalid");
                    });
                }
                fix_modifiers(modifiers);
            });
        }
    });
}

namespace {

template <class Fix>
void attribute_ids(Tree& t, Fix&& fix) {  // AttributesRenameFix.fixEntity
    for (Tree& a : elements(get(t, "attributes"))) fix_string(get(a, "id"), fix);
}

}  // namespace

void entity_attribute_id_prefix(Tree& t, const Step&, Said&) { attribute_ids(t, attribute_without_prefix); }
void entity_nameplate_to_name_tag(Tree& t, const Step&, Said&) { attribute_ids(t, attribute_name_tag); }

void boat_split(Tree& t, const Step&, Said&) {
    static constexpr sv kWoods[] = {"spruce", "birch", "jungle", "acacia", "cherry", "dark_oak", "mangrove"};
    const bool chest = namespaced(text_or(get(t, "id"))) == "minecraft:chest_boat";
    const Tree type = take(t, "Type");
    const sv of = text_or(&type);
    std::string id = "minecraft:";
    if (of == "bamboo")
        id += chest ? "bamboo_chest_raft" : "bamboo_raft";
    else
        id.append(among(kWoods, of) ? of : sv("oak")).append(chest ? "_chest_boat" : "_boat");
    set(t, "id", text(id));
}

void entity_salmon_size(Tree& t, const Step&, Said&) {
    if (text_or(get(t, "type"), "medium") != "large") set(t, "type", text("medium"));
}

void tnt_minecart_fuse(Tree& t, const Step&, Said&) { rename(t, "TNTFuse", "fuse"); }

// ---------------------------------------------------------------------------- 1.21.5 on

// EntityAttributeBaseValueFix, the six of them: a follow range that was the default of its day
void entity_attribute_base_value(Tree& t, const Step&, Said&) {
    static constexpr struct {
        sv id;
        double was, is;
    } kRanges[] = {{"minecraft:villager", 48, 16}, {"minecraft:bee", 48, 16},          {"minecraft:allay", 48, 16},
                   {"minecraft:llama", 40, 16},    {"minecraft:piglin_brute", 16, 12}, {"minecraft:warden", 16, 24}};
    const std::string id = namespaced(text_or(get(t, "id")));
    for (const auto& r : kRanges)
        if (r.id == id)
            for (Tree& a : elements(get(t, "attributes")))
                if (namespaced(text_or(get(a, "id"))) == "minecraft:follow_range") {
                    const double base = double_or(get(a, "base"), 0);
                    set(a, "base", of_double(base == r.was ? r.is : base));
                }
}

void drop_chances_format(Tree& t, const Step&, Said&) {
    static constexpr float kDefault = 0.085f;
    Tree armor = take(t, "ArmorDropChances"), hands = take(t, "HandDropChances");
    const Tree body = take(t, "body_armor_drop_chance");
    Tree chances = map();
    const auto add = [&](std::span<const Tree> all, std::initializer_list<sv> slots) {
        usize i = 0;
        for (const sv slot : slots) {
            if (i >= all.size()) break;
            if (const float chance = float_or(&all[i], kDefault); chance != kDefault) set(chances, slot, of_float(chance));
            ++i;
        }
    };
    add(elements(armor), {"feet", "legs", "chest", "head"});
    add(elements(hands), {"mainhand", "offhand"});
    if (const float chance = float_or(&body, kDefault); chance != kDefault) set(chances, "body", of_float(chance));
    if (!is_empty_map(chances)) set(t, "drop_chances", std::move(chances));
}

void area_effect_cloud_duration_scale(Tree& t, const Step&, Said&) { set(t, "potion_duration_scale", of_float(0.25f)); }

void saddle_equipment_slot(Tree& t, const Step&, Said&) {
    const std::string id = namespaced(text_or(get(t, "id")));
    if (id == "minecraft:pig" || id == "minecraft:strider") {
        const Tree flag = take(t, "Saddle");
        if (!bool_or(&flag, false)) return;
        Tree saddle = map();
        set(saddle, "id", text("minecraft:saddle"));
        set(saddle, "count", of_int(1));
        set(t, "saddle", std::move(saddle));
    } else {
        if (!get(t, "SaddleItem")) return;
        rename(t, "SaddleItem", "saddle");
    }
    if (Tree* const chances = get(t, "drop_chances"); !chances || chances->type() != kCompound) set(t, "drop_chances", map());
    set(*get(t, "drop_chances"), "saddle", of_float(2));
}

void equipment_format(Tree& t, const Step&, Said&) {
    Tree armor = take(t, "ArmorItems"), hands = take(t, "HandItems"), body = take(t, "body_armor_item"),
         saddle = take(t, "saddle");
    Tree equipment = map();
    // (A place that is empty is a stack without an id.)
    const auto add = [&](std::span<Tree> all, std::initializer_list<sv> slots) {
        usize i = 0;
        for (const sv slot : slots) {
            if (i >= all.size()) break;
            if (is_text(get(all[i], "id"))) set(equipment, slot, std::move(all[i]));
            ++i;
        }
    };
    add(elements(hands), {"mainhand", "offhand"});
    add(elements(armor), {"feet", "legs", "chest", "head"});
    set(equipment, "body", std::move(body));
    set(equipment, "saddle", std::move(saddle));
    if (!is_empty_map(equipment)) set(t, "equipment", std::move(equipment));
}

void entity_fall_distance(Tree& t, const Step&, Said&) {
    rename(t, "FallDistance", "fall_distance", [](Tree& v) { v = of_double(static_cast<double>(float_or(&v, 0))); });
}

void thrown_potion_split(Tree& t, const Step&, Said&) {
    const Tree* const item = get(t, "Item");
    const bool lingering = item && text_or(get(*item, "id")) == "minecraft:lingering_potion";
    set(t, "id", text(lingering ? "minecraft:lingering_potion" : "minecraft:splash_potion"));
}

void inline_block_pos_format(Tree& t, const Step&, Said&) {
    fix_inline_block_pos(t, "SleepingX", "SleepingY", "SleepingZ", "sleeping_pos");
    const std::string id = namespaced(text_or(get(t, "id")));
    if (id == "minecraft:vex") {
        rename(t, "LifeTicks", "life_ticks");
        fix_inline_block_pos(t, "BoundX", "BoundY", "BoundZ", "bound_pos");
    } else if (id == "minecraft:phantom") {
        rename(t, "Size", "size");
        fix_inline_block_pos(t, "AX", "AY", "AZ", "anchor_pos");
    } else if (id == "minecraft:turtle") {
        for (const sv name : {"TravelPosX", "TravelPosY", "TravelPosZ"}) drop(t, name);
        fix_inline_block_pos(t, "HomePosX", "HomePosY", "HomePosZ", "home_pos");
        rename(t, "HasEgg", "has_egg");
    } else if (id == "minecraft:item_frame" || id == "minecraft:glow_item_frame" || id == "minecraft:painting" ||
               id == "minecraft:leash_knot") {
        fix_inline_block_pos(t, "TileX", "TileY", "TileZ", "block_pos");
    }
}

// NamedEntityConvertUncheckedFix ("AreaEffectCloudCustomParticleFix"): the same particle, of which the new schema says
// "custom_particle".
void area_effect_cloud_custom_particle(Tree& t, const Step&, Said&) {
    if (const Tree* const particle = get(t, "Particle"); particle && !is_aside(*particle))
        rename(t, "Particle", "custom_particle");
}

// AddFieldFix. (The jar's own hands back what lies at the path in the place of the entity, which then has lost all else it was: a
// waypoint's icon was in snapshots of 1.21.6 alone, and nobody can have missed it. Here the entity stays.)
void entity_locator_bar_style(Tree& t, const Step&, Said&) {
    if (Tree* const icon = get(t, "locator_bar_icon")) set(*icon, "style", text("minecraft:default"));
}

void copper_golem_weather_state(Tree& t, const Step&, Said&) {
    if (Tree* const state = get(t, "weather_state")) {
        const i32 id = int_or(state, 0);
        *state = text(id == 1 ? "exposed" : id == 2 ? "weathered" : id == 3 ? "oxidized" : "unaffected");
    }
}

// VillagerSetVillagerDataFinalized, ZombieVillagerSetVillagerDataFinalized
void villager_data_finalized(Tree& t, const Step&, Said&) { set(t, "VillagerDataFinalized", of_bool(true)); }

// RemoveBlockEntityTagFix, "FallingBlockEntityRemoveBlockEntityTagFix"
void falling_block_remove_bed(Tree& t, const Step&, Said&) {
    const Tree* const tag = get(t, "TileEntityData");
    if (tag && namespaced(text_or(get(*tag, "id"))) == "minecraft:bed") drop(t, "TileEntityData");
}

}  // namespace nbt::upgrade
