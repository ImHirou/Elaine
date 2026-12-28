// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/items/loot_validation.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

#include "server/items/jar_loot.hpp"
#include "server/packs/attributes.hpp"

#include PROTO_GEN_BIOMES_HPP

namespace server {

namespace loot_key {

u32 allowed(std::string_view context) {
    static constexpr struct {
        std::string_view name;
        u32 keys;
    } kSets[] = {
        // LootContextParamSets: what each requires, and what is optional
        {"empty", 0},
        {"generic", (1u << 16) - 1},
        {"chest", kOrigin | kThis},
        {"command_predicate", kOrigin | kThis},
        {"command_modifier", kOrigin | kThis},
        {"command_slot_source", kOrigin | kContainer | kThis},
        {"command_compute_default", kThis | kOrigin},
        {"command_compute_position", kThis | kOrigin | kBlockState | kBlockEntity},
        {"command_compute_entity", kThis | kOrigin | kTargetEntity},
        {"selector", kOrigin | kThis},
        {"villager_trade", kOrigin | kThis | kAdditionalCost},
        {"fishing", kOrigin | kTool | kThis},
        {"entity", kThis | kOrigin | kDamageSource | kAttacker | kDirectAttacker | kLastPlayer},
        {"equipment", kOrigin | kThis},
        {"archaeology", kOrigin | kThis | kTool},
        {"gift", kOrigin | kThis},
        {"barter", kThis},
        {"vault", kOrigin | kThis | kTool},
        {"advancement_reward", kThis | kOrigin},
        {"advancement_entity", kThis | kOrigin},
        {"advancement_location", kThis | kOrigin | kTool | kBlockState | kBlockEntity},
        {"block_use", kThis | kOrigin | kBlockState},
        {"block", kBlockState | kOrigin | kTool | kThis | kBlockEntity | kExplosionRadius},
        {"shearing", kOrigin | kThis | kTool},
        {"entity_interact", kTargetEntity | kInteracting | kTool},
        {"block_interact", kBlockState | kOrigin | kBlockEntity | kInteracting | kTool},
        {"container_process", kBlockEntity | kBlockState | kContainer | kOrigin},
        {"enchanted_damage", kThis | kEnchantmentLevel | kOrigin | kDamageSource | kDirectAttacker | kAttacker},
        {"enchanted_item", kTool | kEnchantmentLevel},
        {"enchanted_location", kThis | kEnchantmentLevel | kOrigin | kEnchantmentActive},
        {"enchanted_entity", kThis | kEnchantmentLevel | kOrigin},
        {"hit_block", kThis | kEnchantmentLevel | kOrigin | kBlockState},
    };
    const auto* const at = std::find_if(std::begin(kSets), std::end(kSets), [&](const auto& s) { return s.name == context; });
    return at == std::end(kSets) ? ~0u : at->keys;
}

}  // namespace loot_key

namespace {

using namespace loot_key;

bool positional(u32 attribute) { return proto::gen::environment::kAttributes[attribute].positional; }

// LootItemCondition.ContextUser.requiredContextParams; nought: it asks for nothing, or is none of these.
u32 required(const LootCondition& c) {
    using C = LootCondition;
    switch (c.kind) {
        case C::kEntityProperties:
        case C::kEntityScores: return 1u << static_cast<u32>(c.target);
        case C::kKilledByPlayer: return kLastPlayer;
        case C::kMatchBlock: return kBlockState | (c.block.front().asks_the_entity() ? kBlockEntity : 0u);
        case C::kMatchTool: return kTool;
        case C::kDamageSourceProperties: return kOrigin | kDamageSource;
        case C::kLocationCheck: return kOrigin;
        case C::kEnchantmentActiveCheck: return kEnchantmentActive;
        case C::kEnvironmentAttributeCheck: return positional(c.attribute->attribute) ? kOrigin : 0u;
        default: return 0;
    }
}

std::string_view key_name(u32 key) {
    static constexpr std::string_view kNames[] = {"this_entity",
                                                  "attacking_entity",
                                                  "direct_attacking_entity",
                                                  "last_damage_player",
                                                  "target_entity",
                                                  "interacting_entity",
                                                  "origin",
                                                  "block_state",
                                                  "block_entity",
                                                  "tool",
                                                  "damage_source",
                                                  "explosion_radius",
                                                  "additional_cost_component_allowed",
                                                  "container",
                                                  "enchantment_level",
                                                  "enchantment_active"};
    static_assert(std::size(kNames) == 16);
    return kNames[key];
}

}  // namespace

void LootValidation::no(std::string what) {
    if (good()) why_ = std::move(what);
}

bool LootValidation::pay() {
    if (LIKELY(--left_ > 0)) return true;
    no("It is more than one line may ask for");
    return false;
}

void LootValidation::needs(u32 keys, std::string_view who) {
    const u32 missing = keys & ~allowed_;
    if (LIKELY(missing == 0)) return;
    no(std::string(who) + " asks for minecraft:" + std::string(key_name(static_cast<u32>(std::countr_zero(missing)))) +
       ", which is not provided in this context");
}

template <class T>
void LootValidation::named(const T* what, std::string_view name) {
    // (That there is one of the name is held against the registry as it is read; a circle of names, which vanilla reports here,
    // is refused with the pack: loot_problems.)
    if (!what || names_ >= LootContext::kMostNames || !seen_.insert(what).second) return;
    const bool was = good();
    ++names_;
    (*this)(*what);
    --names_;
    if (was && !good()) why_ = std::string(name) + ": " + why_;
}

LootValidation::Always LootValidation::always(const LootCondition& c) {
    using C = LootCondition;
    if (!pay()) return Always::kUnknown;
    switch (c.kind) {
        case C::kNamed: {
            const LootCondition* const what = named_condition(packs_, c.name);
            if (!what || names_ >= LootContext::kMostNames) return Always::kUnknown;
            if (const auto at = known_.find(what); at != known_.end()) return at->second;
            ++names_;
            const Always is = always(*what);
            --names_;
            return known_[what] = is;
        }
        case C::kInverted: {
            const Always is = c.terms.empty() ? Always::kUnknown : always(c.terms[0]);
            return is == Always::kTrue ? Always::kFalse : is == Always::kFalse ? Always::kTrue : is;
        }
        case C::kAllOf:    // TriBool.and: one that is false makes it false, one that is not known not known
        case C::kAnyOf: {  // TriBool.or
            const Always ends = c.kind == C::kAllOf ? Always::kFalse : Always::kTrue;
            Always is = c.kind == C::kAllOf ? Always::kTrue : Always::kFalse;
            for (const LootCondition& t : c.terms) {
                const Always one = always(t);
                if (one == ends) return ends;
                if (one == Always::kUnknown) is = Always::kUnknown;
            }
            return is;
        }
        // ExplosionCondition: "if (!allowed.contains(EXPLOSION_RADIUS)) return true"
        case C::kSurvivesExplosion: return allowed_ & kExplosionRadius ? Always::kUnknown : Always::kTrue;
        default: return required(c) & ~allowed_ ? Always::kFalse : Always::kUnknown;
    }
}

bool LootValidation::can_pass(const std::vector<LootCondition>& c) {
    if (c.empty()) return true;
    (*this)(c[0]);
    return always(c[0]) != Always::kFalse;
}

void LootValidation::operator()(const LootCondition& c) {
    using C = LootCondition;
    if (!pay()) return;
    if (c.kind == C::kNamed) return named(named_condition(packs_, c.name), c.name);
    for (const LootCondition& t : c.terms) (*this)(t);
    if (c.kind != C::kRandomChance) (*this)(c.number);  // (LootItemRandomChanceCondition.validate is empty)
    (*this)(c.range);
    for (const auto& [objective, range] : c.scores) (*this)(range);
}

void LootValidation::operator()(const LootRange& r) {
    for (const LootNumber& n : r.ends) (*this)(n);
}

void LootValidation::operator()(const LootNumber& n) {
    using N = LootNumber;
    if (n.kind == N::kConstant || !pay()) return;
    switch (n.kind) {
        case N::kNamed: return named(named_number(packs_, n.name, n.whole), n.name);
        case N::kConditional: {  // on_true, on_false: each where the condition may be that
            if (n.conditions.empty() || n.terms.size() < 2) break;
            (*this)(n.conditions[0]);
            const Always is = always(n.conditions[0]);
            if (is != Always::kFalse) (*this)(n.terms[0]);
            if (is != Always::kTrue) (*this)(n.terms[1]);
            return;
        }
        case N::kDispatcher:  // DispatcherProvider.Case.validate; the default behind them
            for (usize i = 0; i < n.terms.size(); ++i) {
                if (i < n.conditions.size()) {
                    (*this)(n.conditions[i]);
                    if (always(n.conditions[i]) == Always::kFalse) continue;
                }
                (*this)(n.terms[i]);
            }
            return;
        case N::kEnchantmentLevel: needs(kEnchantmentLevel, "minecraft:enchantment_level"); break;
        case N::kEnvironmentAttribute:
            if (positional(static_cast<u32>(n.value))) needs(kOrigin, "minecraft:environment_attribute");
            break;
        case N::kScore:
            if (n.of_target) needs(n.target, "minecraft:score");
            break;
        default: break;
    }
    if (n.of_level) needs(kEnchantmentLevel, "minecraft:enchantment_level");
    for (const LootNumber& t : n.terms) (*this)(t);
    for (const LootCondition& c : n.conditions) (*this)(c);
}

void LootValidation::operator()(const SlotSource& s) {
    if (!pay()) return;
    if (s.kind == SlotSource::kNamed) return named(named_slot_source(packs_, s.name), s.name);
    if (s.kind == SlotSource::kRange) switch (s.of) {
            case SlotSource::kContainer: needs(kContainer, "minecraft:slot_range"); break;
            case SlotSource::kBlockEntity: needs(kBlockEntity, "minecraft:slot_range"); break;
            case SlotSource::kTarget: needs(s.target, "minecraft:slot_range"); break;
            case SlotSource::kThis: needs(kThis, "minecraft:slot_range"); break;
        }
    for (const SlotSource& t : s.terms) (*this)(t);
}

// LootItemConditionalFunction.validate: nothing of one whose condition cannot pass.
void LootValidation::operator()(const ItemModifier& f) {
    using M = ItemModifier;
    if (!pay()) return;
    if (f.kind == M::kNamed) return named(named_modifier(packs_, f.name), f.name);
    if (!can_pass(f.condition)) return;
    switch (f.kind) {
        case M::kApplyBonus: needs(kTool, "minecraft:apply_bonus"); break;
        case M::kCopyState: needs(kBlockState, "minecraft:copy_state"); break;
        case M::kEnchantedCountIncrease: needs(kAttacker, "minecraft:enchanted_count_increase"); break;
        case M::kEnchantRandomly:
            if (f.priced) needs(kAdditionalCost, "minecraft:enchant_randomly");
            break;
        case M::kEnchantWithLevels:
            if (f.priced) needs(kAdditionalCost, "minecraft:enchant_with_levels");
            break;
        case M::kExplorationMap: needs(kOrigin, "minecraft:exploration_map"); break;
        case M::kFillPlayerHead: needs(f.target, "minecraft:fill_player_head"); break;
        case M::kSetName:
        case M::kSetLore:
            if (f.for_target) needs(f.target, f.kind == M::kSetName ? "minecraft:set_name" : "minecraft:set_lore");
            break;
        case M::kCopyName:
        case M::kCopyComponents:
        case M::kCopyCustomData: {
            constexpr std::string_view kWho = "What it copies from";
            if (f.source == M::kOfEntity) needs(f.target, kWho);
            if (f.source == M::kOfBlock) needs(kBlockEntity, kWho);
            if (f.source == M::kOfTool) needs(kTool, kWho);
            break;
        }
        default: break;
    }
    for (const ItemModifier& t : f.terms) (*this)(t);
    (*this)(f.number);
    for (const LootNumber& n : f.bounds) (*this)(n);
    for (const auto& [id, n] : f.each) (*this)(n);
    for (const ItemModifier::Listed& l : f.list)
        for (const LootNumber& n : l.numbers) (*this)(n);
    for (const ItemModifier::Attribute& a : f.attributes) (*this)(a.amount);
    for (const LootEntry& e : f.entries) (*this)(e);
}

void LootValidation::operator()(const LootEntry& e) {
    using E = LootEntry;
    if (!pay()) return;
    const bool several = e.kind == E::kAlternatives || e.kind == E::kSequence || e.kind == E::kGroup;
    // LootPoolEntryContainer.validate, and behind it UniformContainerBase's, which looks at the modifier whatever the condition
    // says: only one that has others in it passes its own over.
    if (can_pass(e.condition) || !several)
        for (const ItemModifier& f : e.modifier) (*this)(f);
    for (const LootTable& t : e.tables) (*this)(t);
    for (const SlotSource& s : e.slots) (*this)(s);
    for (const LootEntry& c : e.children) (*this)(c);
}

void LootValidation::operator()(const LootTable& t) {
    if (!pay()) return;
    if (!t.name.empty()) return named(named_loot_table(packs_, t.name), t.name);
    for (const LootPool& p : t.pools) {
        if (!can_pass(p.condition)) continue;
        for (const ItemModifier& f : p.modifier) (*this)(f);
        for (const LootEntry& e : p.entries) (*this)(e);
        (*this)(p.rolls), (*this)(p.bonus_rolls);
    }
    for (const ItemModifier& f : t.modifier) (*this)(f);
}

}  // namespace server
