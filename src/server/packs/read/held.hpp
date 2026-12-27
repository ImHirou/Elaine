// SPDX-License-Identifier: GPL-3.0-or-later
// What a file that is read once is held against, beside its codec: a condition, a number, a modifier that stands in it may name
// none of a file - those registries are filled by a `/reload`, and are not there yet (RegistryFileCodec.decode: "Registry does
// not exist: {}") -, and may ask for nothing that its context has not (Validatable.validatorForContext,
// LootContextUser.getReferencedContextParams).
#pragma once

#include <algorithm>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "server/items/item_modifier.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/loot_table.hpp"
#include "server/items/slot_source.hpp"
#include "server/packs/attributes.hpp"

#include PROTO_GEN_BIOMES_HPP

namespace server::packs {

// (`asked`: vanilla's `validate` comes to it. Some it passes over - what a chance is, how many dyes -: there a name is as wrong,
// and the rest is not.)
class HeldAgainst {
  public:
    // `given`: the parameters its context has (LootContextParamSets), by their names; it stays where it is.
    HeldAgainst(std::string& why, std::span<const std::string_view> given) : why_(why), given_(given) {}
    bool good() const { return good_; }

    void operator()(const LootNumber& n, bool asked = true) {
        using N = LootNumber;
        if (n.kind == N::kNamed) return name(n.whole ? LootRegistry::kInt : LootRegistry::kFloat);
        if (asked && n.of_level) param("minecraft:enchantment_level");
        if (asked && n.kind == N::kScore && n.of_target) target(n.target);
        if (asked && n.kind == N::kEnvironmentAttribute && proto::gen::environment::kAttributes[n.value].positional)
            param("minecraft:origin");
        if (asked && n.terms.empty() &&
            (n.kind == N::kAvg || n.kind == N::kMax || n.kind == N::kMin || n.kind == N::kMul || n.kind == N::kAdd ||
             n.kind == N::kLength))
            no("Must have at least 1 element: inputs");
        for (const LootNumber& t : n.terms) (*this)(t, asked);
        for (const LootCondition& c : n.conditions) (*this)(c, asked);
    }
    void operator()(const LootRange& r, bool asked = true) {
        for (const LootNumber& n : r.ends) (*this)(n, asked);
    }
    void operator()(const LootCondition& c, bool asked = true) {
        using C = LootCondition;
        if (c.kind == C::kNamed) return name(LootRegistry::kPredicate);
        if (asked) switch (c.kind) {
                case C::kRandomChanceWithEnchantedBonus: param("minecraft:attacking_entity"); break;
                case C::kEntityProperties: param("minecraft:origin"); [[fallthrough]];
                case C::kEntityScores: target(c.target); break;
                case C::kKilledByPlayer: param("minecraft:last_damage_player"); break;
                case C::kMatchBlock:
                    param("minecraft:block_state");
                    if (c.block.front().asks_the_entity()) param("minecraft:block_entity");
                    break;
                case C::kMatchTool:
                case C::kTableBonus: param("minecraft:tool"); break;
                case C::kSurvivesExplosion: param("minecraft:explosion_radius"); break;
                case C::kDamageSourceProperties: param("minecraft:origin"), param("minecraft:damage_source"); break;
                case C::kLocationCheck: param("minecraft:origin"); break;
                case C::kEnchantmentActiveCheck: param("minecraft:enchantment_active"); break;
                case C::kEnvironmentAttributeCheck:
                    if (proto::gen::environment::kAttributes[c.attribute->attribute].positional) param("minecraft:origin");
                    break;
                default: break;
            }
        for (const LootCondition& t : c.terms) (*this)(t, asked);
        (*this)(c.number, c.kind != C::kRandomChance && asked);  // (LootItemRandomChanceCondition has no `validate` of its own)
        (*this)(c.range, asked);
        for (const auto& [objective, range] : c.scores) (*this)(range, asked);
    }
    void operator()(const SlotSource& s) {
        if (s.kind == SlotSource::kNamed) return name(LootRegistry::kSlotSource);
        if (s.kind == SlotSource::kRange) switch (s.of) {
                case SlotSource::kContainer: param("minecraft:container"); break;
                case SlotSource::kBlockEntity: param("minecraft:block_entity"); break;
                case SlotSource::kTarget: target(s.target); break;
                case SlotSource::kThis: break;
            }
        for (const SlotSource& t : s.terms) (*this)(t);
    }
    void operator()(const ItemModifier& f) {
        using M = ItemModifier;
        if (f.kind == M::kNamed) return name(LootRegistry::kModifier);
        switch (f.kind) {
            case M::kApplyBonus: param("minecraft:tool"); break;
            case M::kCopyState: param("minecraft:block_state"); break;
            case M::kEnchantedCountIncrease: param("minecraft:attacking_entity"); break;
            case M::kFillPlayerHead: target(f.target); break;
            case M::kSetName:
            case M::kSetLore:
                if (f.for_target) target(f.target);
                break;
            case M::kCopyName:
            case M::kCopyComponents:
            case M::kCopyCustomData:
                if (f.source == M::kOfEntity) target(f.target);
                if (f.source == M::kOfBlock) param("minecraft:block_entity");
                if (f.source == M::kOfTool) param("minecraft:tool");
                break;
            default: break;
        }
        for (const LootCondition& c : f.condition) (*this)(c);
        for (const ItemModifier& t : f.terms) (*this)(t);
        (*this)(f.number, f.kind != M::kSetRandomDyes);  // (SetRandomDyesFunction has none either)
        for (const LootNumber& n : f.bounds) (*this)(n);
        for (const auto& [id, n] : f.each) (*this)(n);
        for (const ItemModifier::Listed& l : f.list)
            for (const LootNumber& n : l.numbers) (*this)(n);
        for (const ItemModifier::Attribute& a : f.attributes) (*this)(a.amount);
        for (const LootEntry& e : f.entries) (*this)(e);
    }
    void operator()(const LootEntry& e) {
        using E = LootEntry;
        for (const LootCondition& c : e.condition) (*this)(c);
        for (const ItemModifier& f : e.modifier) (*this)(f);
        for (const LootTable& t : e.tables) (*this)(t);
        for (const SlotSource& s : e.slots) (*this)(s);
        if ((e.kind == E::kAlternatives || e.kind == E::kSequence || e.kind == E::kGroup) && e.children.empty())
            no("Empty children list");
        for (usize i = 0; i < e.children.size(); ++i) {
            if (e.kind == E::kAlternatives && i + 1 < e.children.size() && e.children[i].condition.empty())
                no("Unreachable entry!");
            (*this)(e.children[i]);
        }
    }
    void operator()(const LootTable& t) {
        if (!t.name.empty()) return name(LootRegistry::kTable);
        for (const LootPool& p : t.pools) {
            for (const LootEntry& e : p.entries) (*this)(e);
            for (const LootCondition& c : p.condition) (*this)(c);
            for (const ItemModifier& f : p.modifier) (*this)(f);
            (*this)(p.rolls), (*this)(p.bonus_rolls);
        }
        for (const ItemModifier& f : t.modifier) (*this)(f);
    }

  private:
    void no(std::string what) {
        if (good_) why_ = std::move(what);
        good_ = false;
    }
    void name(LootRegistry which) { no("Registry does not exist: " + std::string(loot_registry_name(which))); }
    void param(std::string_view which) {
        if (std::ranges::find(given_, which) != given_.end()) return;
        no("Validation error: parameters [" + std::string(which) + "] are not provided in this context");
    }
    void target(LootTarget of) {
        static constexpr std::string_view kParams[] = {
            "minecraft:this_entity",        "minecraft:attacking_entity", "minecraft:direct_attacking_entity",
            "minecraft:last_damage_player", "minecraft:target_entity",    "minecraft:interacting_entity"};
        static_assert(std::size(kParams) == kLootTargets);
        param(kParams[static_cast<u32>(of)]);
    }

    std::string& why_;
    std::span<const std::string_view> given_;
    bool good_ = true;
};

}  // namespace server::packs
