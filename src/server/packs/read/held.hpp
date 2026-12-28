// SPDX-License-Identifier: GPL-3.0-or-later
// What a file that is read once is held against, beside its codec: a condition, a number, a modifier that stands in it may name
// none of a file - those registries are filled by a `/reload`, and are not there yet (RegistryFileCodec.decode: "Registry does
// not exist: {}") -, and may ask for nothing that its context has not (Validatable.validatorForContext: LootValidation, which
// says what of that is wrong and what is only never so).
#pragma once

#include <string>
#include <string_view>
#include <utility>

#include "server/items/item_modifier.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/loot_table.hpp"
#include "server/items/loot_validation.hpp"
#include "server/items/slot_source.hpp"

namespace server::packs {

class HeldAgainst {
  public:
    // `context`: LootContextParamSets' name for what has it, "villager_trade".
    HeldAgainst(std::string& why, std::string_view context) : why_(why), asks_(loot_key::allowed(context), nullptr) {}
    bool good() const { return good_; }

    // Both, of one that stands in the file: a name wherever it is, and then what it asks for.
    template <class T>
    void operator()(const T& what) {
        names(what);
        if (!good_) return;
        asks_(what);
        if (!asks_.good()) no(asks_.why());
    }
    // Validatable.validateIfConditionCanPass, of one that may be left out: false where nothing can make it true, and nobody looks
    // at what hangs on it - but at the names in that, which are read before.
    bool can_pass(const std::vector<LootCondition>& c) {
        for (const LootCondition& t : c) names(t);
        const bool passes = !good_ || asks_.can_pass(c);
        if (good_ && !asks_.good()) no(asks_.why());
        return passes;
    }

    // The names alone, of all that lies in it.
    void names(const LootNumber& n) {
        if (n.kind == LootNumber::kNamed) return name(n.whole ? LootRegistry::kInt : LootRegistry::kFloat);
        for (const LootNumber& t : n.terms) names(t);
        for (const LootCondition& c : n.conditions) names(c);
    }
    void names(const LootRange& r) {
        for (const LootNumber& n : r.ends) names(n);
    }
    void names(const LootCondition& c) {
        if (c.kind == LootCondition::kNamed) return name(LootRegistry::kPredicate);
        for (const LootCondition& t : c.terms) names(t);
        names(c.number), names(c.range);
        for (const auto& [objective, range] : c.scores) names(range);
    }
    void names(const SlotSource& s) {
        if (s.kind == SlotSource::kNamed) return name(LootRegistry::kSlotSource);
        for (const SlotSource& t : s.terms) names(t);
    }
    void names(const ItemModifier& f) {
        if (f.kind == ItemModifier::kNamed) return name(LootRegistry::kModifier);
        for (const LootCondition& c : f.condition) names(c);
        for (const ItemModifier& t : f.terms) names(t);
        names(f.number);
        for (const LootNumber& n : f.bounds) names(n);
        for (const auto& [id, n] : f.each) names(n);
        for (const ItemModifier::Listed& l : f.list)
            for (const LootNumber& n : l.numbers) names(n);
        for (const ItemModifier::Attribute& a : f.attributes) names(a.amount);
        for (const LootEntry& e : f.entries) names(e);
    }
    void names(const LootEntry& e) {
        for (const LootCondition& c : e.condition) names(c);
        for (const ItemModifier& f : e.modifier) names(f);
        for (const LootTable& t : e.tables) names(t);
        for (const SlotSource& s : e.slots) names(s);
        for (const LootEntry& c : e.children) names(c);
    }
    void names(const LootTable& t) {
        if (!t.name.empty()) return name(LootRegistry::kTable);
        for (const LootPool& p : t.pools) {
            for (const LootEntry& e : p.entries) names(e);
            for (const LootCondition& c : p.condition) names(c);
            for (const ItemModifier& f : p.modifier) names(f);
            names(p.rolls), names(p.bonus_rolls);
        }
        for (const ItemModifier& f : t.modifier) names(f);
    }

  private:
    void no(std::string what) {
        if (good_) why_ = std::move(what);
        good_ = false;
    }
    void name(LootRegistry which) { no("Registry does not exist: " + std::string(loot_registry_name(which))); }

    std::string& why_;
    LootValidation asks_;
    bool good_ = true;
};

}  // namespace server::packs
