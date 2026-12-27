// SPDX-License-Identifier: GPL-3.0-or-later
// Conditions, read and asked (server/items/loot_context.hpp): LootItemConditionTypes of the 26.3 jar, each by its class -
//   InvertedLootItemCondition, AnyOfCondition, AllOfCondition, LootItemRandomChanceCondition,
//   LootItemRandomChanceWithEnchantedBonusCondition, LootItemEntityPropertyCondition, LootItemKilledByPlayerCondition,
//   EntityHasScoreCondition, MatchBlock, MatchTool, BonusLevelTableCondition, ExplosionCondition, DamageSourceCondition,
//   LocationCheck, WeatherCheck, TimeCheck, IntValueCheck, FloatValueCheck, EnchantmentActiveCheck; LootItemCondition's codecs.
// A draw is made where vanilla makes it: what is not reached draws nothing.
#include <algorithm>

#include "item/combat.hpp"
#include "nbt/snbt.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/slot_source.hpp"
#include "server/packs/environment.hpp"

#include PROTO_GEN_BIOMES_HPP

namespace server {

std::unique_ptr<SlotHolder> LootLevel::block_slots(proto::BlockPos) { return nullptr; }
std::unique_ptr<SlotHolder> LootLevel::slots(u32) { return nullptr; }

namespace {
constexpr std::string_view kTargets[kLootTargets] = {"this",          "attacker",          "direct_attacker", "attacking_player",
                                                     "target_entity", "interacting_entity"};
}  // namespace

bool loot_target_named(std::string_view name, LootTarget& out) {
    const auto* const at = std::find(std::begin(kTargets), std::end(kTargets), name);
    if (at == std::end(kTargets)) return false;
    out = static_cast<LootTarget>(at - kTargets);
    return true;
}
bool read_target(LootReading& r, nbt::Tag tag, LootTarget& out) {
    const std::string name = tag.type == nbt::kString ? nbt::to_utf8(tag.str()) : std::string();
    return loot_target_named(name, out) || r.no("Unknown entity target '" + name + "'");
}

bool read_condition(LootReading& r, nbt::Tag tag, LootCondition& out) {
    const LootReading::Deeper deeper(r);
    if (!deeper) return false;
    using C = LootCondition;
    if (tag.type == nbt::kString) {
        out.kind = C::kNamed;
        out.name = loot_name(tag);
        if (out.name.empty()) return r.no("Not a condition");
        return !r.known || named_condition(r.known, out.name) || r.no("Unknown predicate '" + out.name + "'");
    }
    if (tag.type != nbt::kCompound) return r.no("Not a condition");
    if (!tag.get("type")) return r.missing("type");
    const std::string name = loot_name(tag.get("type"));
    const std::string_view type = plain_loot_name(name);
    const nbt::Tag predicate = tag.get("predicate");
    out.any = !predicate;
    if (type == "survives_explosion") return out.kind = C::kSurvivesExplosion, true;
    if (type == "killed_by_player") return out.kind = C::kKilledByPlayer, true;
    if (type == "inverted") {
        out.kind = C::kInverted;
        const nbt::Tag term = tag.get("term");
        return term ? read_condition(r, term, out.terms.emplace_back()) : r.missing("term");
    }
    if (type == "all_of" || type == "any_of") {
        out.kind = type == "all_of" ? C::kAllOf : C::kAnyOf;
        const nbt::Tag terms = tag.get("terms");
        return terms ? each_of_set(r, terms, LootRegistry::kPredicate,
                                   [&](nbt::Tag t) { return read_condition(r, t, out.terms.emplace_back()); })
                     : r.missing("terms");
    }
    if (type == "random_chance") return out.kind = C::kRandomChance, read_number(r, tag, "chance", false, out.number);
    if (type == "random_chance_with_enchanted_bonus") {
        out.kind = C::kRandomChanceWithEnchantedBonus;
        const nbt::Tag chance = tag.get("unenchanted_chance");
        if (!chance.numeric()) return r.missing("unenchanted_chance");
        out.chance = chance.as_float();
        if (!(out.chance >= 0.0f && out.chance <= 1.0f)) return r.no("Value must be within range [0.0;1.0]: unenchanted_chance");
        return read_level_value(r, tag, "enchanted_chance", out.enchanted) &&
               read_entry(r, tag, "enchantment", "minecraft:enchantment", out.id);
    }
    if (type == "table_bonus") {
        out.kind = C::kTableBonus;
        const nbt::Tag chances = tag.get("chances");
        if (!read_entry(r, tag, "enchantment", "minecraft:enchantment", out.id)) return false;
        if (!chances.collection() || chances.size() == 0) return r.missing("chances");
        for (const nbt::Tag c : chances.elements()) {
            if (!c.numeric()) return r.no("Not a number: chances");
            out.chances.push_back(c.as_float());
        }
        return true;
    }
    if (type == "entity_properties") {
        out.kind = C::kEntityProperties;
        const nbt::Tag who = tag.get("entity");
        return (!predicate || read_entity_filter(r, predicate, out.entity.emplace_back())) &&
               (who ? read_target(r, who, out.target) : r.missing("entity"));
    }
    if (type == "entity_scores") {
        out.kind = C::kEntityScores;
        const nbt::Tag scores = tag.get("scores"), who = tag.get("entity");
        if (scores.type != nbt::kCompound) return r.missing("scores");
        const nbt::ByName kept(scores);
        for (const nbt::Tag t : scores.entries()) {
            if (!kept.kept(t)) continue;
            auto& [objective, range] = out.scores.emplace_back();
            objective = nbt::to_utf8(t.name());
            if (!read_range(r, scores, t.name(), true, range)) return false;
        }
        return who ? read_target(r, who, out.target) : r.missing("entity");
    }
    if (type == "match_block") return out.kind = C::kMatchBlock, read_block_filter(r, tag, out.block.emplace_back());
    if (type == "match_tool")
        return out.kind = C::kMatchTool, !predicate || read_item_filter(r, predicate, out.item.emplace_back());
    if (type == "damage_source_properties")
        return out.kind = C::kDamageSourceProperties, !predicate || read_damage_filter(r, predicate, out.damage.emplace_back());
    if (type == "location_check") {
        out.kind = C::kLocationCheck;
        static constexpr std::string_view kOffsets[] = {"offsetX", "offsetY", "offsetZ"};
        for (usize i = 0; i < 3; ++i) {
            const nbt::Tag offset = tag.get(kOffsets[i]);
            if (offset && !offset.numeric()) return r.no("Not a number: " + std::string(kOffsets[i]));
            if (offset) out.offset[i] = offset.as_int();
        }
        return !predicate || read_location_filter(r, predicate, out.location.emplace_back());
    }
    if (type == "weather_check")
        return out.kind = C::kWeatherCheck,
               read_flag(r, tag, "raining", out.raining) && read_flag(r, tag, "thundering", out.thundering);
    if (type == "time_check") {
        out.kind = C::kTimeCheck;
        const nbt::Tag period = tag.get("period");
        out.has_period = static_cast<bool>(period);
        if (period && !period.numeric()) return r.no("Not a number: period");
        if (period) out.period = period.as_long();
        return read_entry(r, tag, "clock", "minecraft:world_clock", out.id) && read_range(r, tag, "value", true, out.range);
    }
    if (type == "int_value_check" || type == "float_value_check") {
        const bool whole = type == "int_value_check";
        out.kind = whole ? C::kIntValueCheck : C::kFloatValueCheck;
        return read_number(r, tag, "value", whole, out.number) && read_range(r, tag, "test", whole, out.range);
    }
    if (type == "enchantment_active_check") {
        out.kind = C::kEnchantmentActiveCheck;
        return tag.get("active") ? read_flag(r, tag, "active", false, out.active) : r.missing("active");
    }
    if (type == "environment_attribute_check") {
        // EnvironmentAttributeCheck: "EnvironmentAttributes.CODEC.dispatchMap("attribute", ...)", with a value by its codec
        out.kind = C::kEnvironmentAttributeCheck;
        const std::string attribute = loot_name(tag.get("attribute"));
        if (attribute.empty()) return r.missing("attribute");
        const u32 its = packs::attribute_named(attribute);
        if (its == ~0u)
            return r.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:environment_attribute]: " + attribute);
        const nbt::Tag value = tag.get("value");
        if (!value) return r.missing("value");
        auto word = std::make_shared<packs::AttributeWord>();
        if (!packs::read_attribute_tag(its, value, *word, r.why)) return false;
        out.attribute = std::move(word);
        return true;
    }
    return r.no("Unknown type of condition '" + name + "'");
}

// ---------------------------------------------------------------------------- asked

i32 enchantment_level_of(LootLevel& level, u32 who, u32 enchantment) {
    if (who == LootLevel::kNobody || !level.flags(who).living) return 0;
    u32 most = 0;
    for (u32 slot = 0; slot < item::equip::kCount; ++slot)
        if (item::enchantment_matches_slot(enchantment, slot))
            most = std::max(most, level.worn(who, slot).enchantment_level(enchantment));
    return static_cast<i32>(most);
}

// (One that there is nothing left for does not hold, and what asked for it comes to nothing: LootWork.)
bool holds(const LootCondition& c, LootContext& ctx) {
    using C = LootCondition;
    if (!ctx.pay()) return false;
    const auto term = [&](const LootCondition& t) { return holds(t, ctx); };
    switch (c.kind) {
        case C::kAlways: return true;
        case C::kNamed: {
            const LootCondition* const of = ctx.names < LootContext::kMostNames && ctx.pay(cost::kName)
                                                ? named_condition(ctx.level.packs(), c.name)
                                                : nullptr;
            if (!of) return false;
            ++ctx.names;
            const bool is = holds(*of, ctx);
            --ctx.names;
            return is;
        }
        case C::kInverted: return !holds(c.terms[0], ctx);
        case C::kAnyOf: return std::any_of(c.terms.begin(), c.terms.end(), term);
        case C::kAllOf: return std::all_of(c.terms.begin(), c.terms.end(), term);
        case C::kRandomChance: {
            const float chance = float_of(c.number, ctx);
            return ctx.next_float() < chance;
        }
        case C::kRandomChanceWithEnchantedBonus: {
            if (!ctx.pay(8 + c.enchanted.nodes)) return false;
            const i32 level = enchantment_level_of(ctx.level, ctx.of(LootTarget::kAttacker), c.id);
            const float chance = level > 0 ? c.enchanted.at(level) : c.chance;
            return ctx.next_float() < chance;
        }
        case C::kEntityProperties:
            return c.any || c.entity[0].matches(ctx.level, ctx.has_origin ? ctx.origin : nullptr, ctx.of(c.target));
        case C::kKilledByPlayer: return ctx.of(LootTarget::kAttackingPlayer) != LootLevel::kNobody;
        case C::kEntityScores: {
            const u32 who = ctx.of(c.target);
            if (who == LootLevel::kNobody) return false;
            const std::string holder = ctx.level.score_name(who);
            return std::all_of(c.scores.begin(), c.scores.end(), [&](const auto& s) {
                i32 value;
                return ctx.pay(2) && ctx.level.score(holder, s.first, value) && s.second.test(ctx, value);
            });
        }
        case C::kMatchBlock:
            return ctx.has_state && c.block[0].matches_state(ctx.state) &&
                   c.block[0].matches_entity(ctx.level, ctx.block, ctx.has_entity);
        case C::kMatchTool: return ctx.tool && (c.any || c.item[0].test(*ctx.tool, ctx.level.work));
        case C::kTableBonus: {
            const u32 level = ctx.tool ? ctx.tool->enchantment_level(c.id) : 0;
            return ctx.next_float() < c.chances[std::min<usize>(level, c.chances.size() - 1)];
        }
        case C::kSurvivesExplosion: return !ctx.explosion_radius || ctx.next_float() <= 1.0f / *ctx.explosion_radius;
        case C::kDamageSourceProperties: {
            if (!ctx.damage || !ctx.has_origin) return false;
            if (c.any) return true;
            const DamageFilter& f = c.damage[0];
            const entity::DamageSource& source = *ctx.damage;
            if (!ctx.pay(static_cast<i64>(f.tags.size()))) return false;
            for (const DamageFilter::Tagged& t : f.tags)
                if ((std::find(t.types.begin(), t.types.end(), source.type) != t.types.end()) != t.expected) return false;
            if (!f.direct.empty() && !f.direct[0].matches(ctx.level, ctx.origin, ctx.level.of_damage(source.direct)))
                return false;
            if (!f.source.empty() && !f.source[0].matches(ctx.level, ctx.origin, ctx.level.of_damage(source.cause))) return false;
            return f.is_direct < 0 || (f.is_direct != 0) == (source.cause == source.direct);  // DamageSource.isDirect
        }
        case C::kLocationCheck:
            return ctx.has_origin && (c.any || c.location[0].matches(ctx.level, ctx.origin[0] + c.offset[0],
                                                                     ctx.origin[1] + c.offset[1], ctx.origin[2] + c.offset[2]));
        case C::kWeatherCheck:
            return (c.raining < 0 || (c.raining != 0) == ctx.level.raining()) &&
                   (c.thundering < 0 || (c.thundering != 0) == ctx.level.thundering());
        case C::kTimeCheck: {
            i64 time = ctx.level.clock(c.id);
            if (c.has_period) {
                if (c.period == 0) return ctx.stop(), false;  // ("time % 0": an exception, and an error of the command)
                time = c.period == -1 ? 0 : time % c.period;
            }
            return c.range.test(ctx, static_cast<i32>(time));
        }
        case C::kIntValueCheck: return c.range.test(ctx, int_of(c.number, ctx));
        case C::kFloatValueCheck: return c.range.test(ctx, float_of(c.number, ctx));
        case C::kEnchantmentActiveCheck: return ctx.enchantment_active == static_cast<i8>(c.active);
        case C::kEnvironmentAttributeCheck: {
            const packs::AttributeWord& its = *c.attribute;
            // (MobSpawnSettings has no `equals`: no two are the same, and nothing is worked out for that.)
            if (its.attribute == proto::gen::environment::attribute::kGameplayNaturalMobSpawns) return false;
            return packs::same_value(its.attribute, packs::value_of(its),
                                     ctx.level.environment(its.attribute, ctx.has_origin ? ctx.origin : nullptr));
        }
    }
    return false;
}

packs::AttributeValue LootLevel::environment(u32 attribute, const double*) { return packs::default_value(attribute); }

}  // namespace server
