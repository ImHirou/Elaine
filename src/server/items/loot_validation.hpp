// SPDX-License-Identifier: GPL-3.0-or-later
// Whether a loot table, a condition, a modifier, a number or a slot source may be used where a line names it: `validate` of
// vanilla's classes of them (Validatable, ValidationContext, 26.4), as an argument of a command asks it (ValidationWrapper).
//
// What a caller has to say of a draw - who, where, with what - are the keys of its context (LootContextParamSets, by the names of
// minecraft:context_key_set). A function, a number, a slot source that asks for one that the context has not is wrong; a
// condition that does is not: it is never true there (LootItemCondition.constantValue), and what is done only where it holds is
// not looked at. So `blocks/stone` may be drawn as a chest's loot - no tool, no silk touch - and `blocks/coal_ore` may not: how
// much coal there is asks for the tool's fortune.
//
// Vanilla names what is wrong in its log, and tells who typed the line that it stands there. What it warns of - a condition that
// is never false, an entry behind one that always is taken - is not looked for here.
#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/types.hpp"
#include "server/items/item_modifier.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/loot_table.hpp"
#include "server/items/slot_source.hpp"

namespace server {

// LootContextParams, a bit each.
namespace loot_key {
inline constexpr u32 kThis = 1 << 0, kAttacker = 1 << 1, kDirectAttacker = 1 << 2, kLastPlayer = 1 << 3, kTargetEntity = 1 << 4,
                     kInteracting = 1 << 5;  // in the order of LootTarget
inline constexpr u32 kOrigin = 1 << 6, kBlockState = 1 << 7, kBlockEntity = 1 << 8, kTool = 1 << 9, kDamageSource = 1 << 10,
                     kExplosionRadius = 1 << 11, kAdditionalCost = 1 << 12, kContainer = 1 << 13, kEnchantmentLevel = 1 << 14,
                     kEnchantmentActive = 1 << 15;
// ContextKeySet.allowed of the set of that name ("chest"): what a caller of it has, and what it may have. ~0u: there is none.
u32 allowed(std::string_view context);
}  // namespace loot_key

class LootValidation {
  public:
    // `allowed`: the keys there are. `packs`: whose names it may name, beside the jar's (null: none). `most`: how much is looked
    // at. (What is named is looked at once, however many of those that are handed to one of these name it: so all tables of a
    // pack that are of one type are gone through in the time of what they are - loot_problems.)
    LootValidation(u32 allowed, const packs::Library* packs, i64 most = kWorkOfALine)
        : allowed_(allowed), packs_(packs), left_(most) {}

    void operator()(const LootTable& t);
    void operator()(const LootCondition& c);
    void operator()(const ItemModifier& f);
    void operator()(const LootNumber& n);
    void operator()(const SlotSource& s);

    // Validatable.validateIfConditionCanPass, of one that may be left out: looked at, and whether anything can make it true.
    bool can_pass(const std::vector<LootCondition>& c);

    bool good() const { return why_.empty(); }
    const std::string& why() const { return why_; }  // the first thing that is wrong, in words of our own

  private:
    // Boolean: what a condition is whoever asks, in this context.
    enum class Always : u8 { kUnknown, kTrue, kFalse };
    Always always(const LootCondition& c);

    void operator()(const LootEntry& e);
    void operator()(const LootRange& r);
    void needs(u32 keys, std::string_view who);
    void needs(LootTarget of, std::string_view who) { needs(1u << static_cast<u32>(of), who); }
    void no(std::string what);
    bool pay();
    // Validatable.validateHolder of what is named: what is behind it, once - a name says the same wherever it stands.
    template <class T>
    void named(const T* what, std::string_view name);

    u32 allowed_;
    const packs::Library* packs_;
    std::string why_;
    u32 names_ = 0;            // how many names deep: as far as anything follows them (LootContext::kMostNames)
    i64 left_;                 // (a pack's files name one another as often as they like: vanilla goes on for as long as it takes)
    std::unordered_set<const void*> seen_;
    std::unordered_map<const LootCondition*, Always> known_;  // of those that are named
};

}  // namespace server
