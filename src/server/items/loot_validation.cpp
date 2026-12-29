// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/items/loot_validation.hpp"

#include <algorithm>
#include <iterator>
#include <span>
#include <utility>

#include "proto/gen/current.hpp"
#include "server/items/jar_loot.hpp"
#include "server/packs/allowance.hpp"
#include "server/packs/attributes.hpp"
#include "server/packs/library.hpp"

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

std::string_view enchantment_name(u32 id) {
    const std::span<const std::string_view> all = proto::reg::enchantment::names();
    return id < all.size() ? all[id] : std::string_view();
}

}  // namespace

void KnownLoot::of(const packs::Library* packs) {
    const u32 version = packs ? packs->version : 0;
    if (LIKELY(packs_ == packs && version_ == version)) return;
    all_.clear();
    packs_ = packs, version_ = version;
}

std::string LootValidation::path() const {
    std::vector<const At*> from;
    for (const At* at = at_; at; at = at->up) from.push_back(at);
    std::string out;
    for (; !from.empty(); from.pop_back()) {
        const At& at = *from.back();
        out += "." + std::string(at.field);
        if (at.index >= 0) out += "[" + std::to_string(at.index) + "]";
        if (!at.key.empty()) out += "[" + std::string(at.key) + "]";
    }
    return out;
}

void LootValidation::no(std::string what) {
    if (good()) why_ = path() + ": " + what;
}

// (What is refused is not looked at any further: nothing makes it good again.)
bool LootValidation::pay(i64 n) {
    if (UNLIKELY(!good())) return false;
    // (Two steps of theirs each, by reckoning and not by measure: a node is some hundred bytes that lie anywhere.)
    if (LIKELY(*left_ >= n && (!known_.may_ || known_.may_->step(2)))) return *left_ -= n, true;
    *left_ = 0, too_much_ = true;
    return false;
}

void LootValidation::needs(u32 keys) {
    u32 missing = keys & ~allowed_;
    if (LIKELY(missing == 0)) return;
    std::string all;  // (as a set is said, of what `ContextKey.toString` makes)
    for (; missing != 0; missing &= missing - 1)
        all += (all.empty() ? "<parameter minecraft:" : ", <parameter minecraft:") +
               std::string(key_name(static_cast<u32>(std::countr_zero(missing)))) + ">";
    no("Parameters [" + all + "] are not provided in this context");
}

struct LootValidation::Aside {
    LootValidation& v;
    i64 left;
    i64* const was_left;
    const At* const was_at;
    explicit Aside(LootValidation& of)
        : v(of), left(of.line_.of_one), was_left(std::exchange(of.left_, &left)), was_at(std::exchange(of.at_, nullptr)) {
        ++v.names_;
    }
    // (It is begun where all was good yet, and what is wrong in it is for who asked to say.)
    ~Aside() {
        --v.names_;
        v.left_ = was_left, v.at_ = was_at;
        v.why_.clear(), v.too_much_ = false;
    }
    Aside(const Aside&) = delete;
    Aside& operator=(const Aside&) = delete;
};

template <class T>
const KnownLoot::One& LootValidation::known(const T& what) {
    const auto [at, fresh] = known_.all_.try_emplace({&what, allowed_});
    KnownLoot::One& one = at->second;  // (it stays where it is, whatever comes beside it)
    if (LIKELY(!fresh)) return one;
    if (known_.may_) known_.may_->keep(sizeof(*at) + 32);  // (refused: the next step is, too)
    const Aside by_itself(*this);
    (*this)(what);
    one.cost = line_.of_one - by_itself.left, one.too_dear = too_much_;
    one.wrong = why_;
    return one;
}

template <class T>
void LootValidation::named(const T* what, std::string_view registry, std::string_view name) {
    // (That there is one of the name is held against the registry as it is read; a circle of names, which vanilla reports here,
    // is refused with the pack: loot_problems.)
    if (!what || names_ >= LootContext::kMostNames) return;
    const KnownLoot::One& one = known(*what);
    // A line pays once for what it names. What is named in that it has paid for with it, each time it is: so the price of a line
    // is the same whoever has asked before it.
    if (names_ == 0 && !line_.paid.insert({what, allowed_}).second) return;
    if (UNLIKELY(one.too_dear)) return void(too_much_ = true);
    if (!pay(one.cost) || LIKELY(one.wrong.empty())) return;
    // ElementReferencePathElement; of what the line itself is a name of, RootElementPathElement.
    why_ = path();
    if (!at_ || !at_->bare)
        why_ += std::string(at_ || names_ != 0 ? "->{" : "{") + std::string(name) + "@" + std::string(registry) + "}";
    why_ += one.wrong;
}

LootValidation::Always LootValidation::always(const LootCondition& c) {
    using C = LootCondition;
    if (!pay()) return Always::kUnknown;
    switch (c.kind) {
        case C::kNamed: {
            const LootCondition* const what = named_condition(packs_, c.name);
            if (!what || names_ >= LootContext::kMostNames) return Always::kUnknown;
            KnownLoot::One& one = known_.all_[{what, allowed_}];  // (it is there: whoever asks this has looked at it first)
            if (!one.weighed) {
                const Aside by_itself(*this);
                one.weighed = true;
                one.always = always(*what);
            }
            return one.always;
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
    in("condition", c[0]);
    return always(c[0]) != Always::kFalse;
}

void LootValidation::operator()(const LootCondition& c) {
    using C = LootCondition;
    if (!pay()) return;
    switch (c.kind) {
        case C::kNamed: return named(named_condition(packs_, c.name), loot_registry_name(LootRegistry::kPredicate), c.name);
        case C::kInverted: return one_of("term", c.terms);
        case C::kRandomChance: return;  // (LootItemRandomChanceCondition.validate is empty)
        case C::kTimeCheck: return in("value", c.range);
        case C::kIntValueCheck:
        case C::kFloatValueCheck: return in("value", c.number), in("range", c.range);
        default: break;
    }
    in("terms", c.terms);
    for (const auto& [objective, range] : c.scores) {
        const Into there(*this, "scores", -1, objective);
        (*this)(range);
    }
}

void LootValidation::operator()(const LootRange& r) {  // IntRangePredicate, FloatRangePredicate: Point, Line; IntLimit
    if (r.point) {
        if (!r.ends.empty()) (*this)(r.ends[0]);
        return;
    }
    usize i = 0;
    if (r.has_min && i < r.ends.size()) in("min", r.ends[i++]);
    if (r.has_max && i < r.ends.size()) in("max", r.ends[i]);
}

void LootValidation::operator()(const LootNumber& n) {
    using N = LootNumber;
    if (n.kind == N::kConstant || !pay()) return;
    const auto two = [&](std::string_view first, std::string_view second) {
        if (!n.terms.empty()) in(first, n.terms[0]);
        if (n.terms.size() > 1) in(second, n.terms[1]);
    };
    switch (n.kind) {
        case N::kConstant: return;
        case N::kNamed:
            return named(named_number(packs_, n.name, n.whole),
                         loot_registry_name(n.whole ? LootRegistry::kInt : LootRegistry::kFloat), n.name);
        case N::kConditional: {  // on_true, on_false: each where the condition may be that
            if (n.conditions.empty() || n.terms.size() < 2) return;
            in("condition", n.conditions[0]);
            const Always is = always(n.conditions[0]);
            if (is != Always::kFalse) in("on_true", n.terms[0]);
            if (is != Always::kTrue) in("on_false", n.terms[1]);
            return;
        }
        case N::kDispatcher:  // DispatcherProvider.Case.validate; the default behind them
            for (usize i = 0; i < n.terms.size(); ++i) {
                if (i >= n.conditions.size()) {
                    in("default", n.terms[i]);
                    continue;
                }
                const Into the_case(*this, "cases", static_cast<i64>(i));
                in("condition", n.conditions[i]);
                if (always(n.conditions[i]) != Always::kFalse) in("value", n.terms[i]);
            }
            return;
        case N::kUniform: return two("min", "max");
        case N::kBinomial: return two("n", "p");
        case N::kPow: return two("base", "exponent");
        case N::kSub:
        case N::kMod:
        case N::kDiv:
        case N::kFloorMod:
        case N::kFloorDiv: return two("left", "right");
        case N::kAbs:
        case N::kNegate:
        case N::kConvert:
        case N::kCeil:
        case N::kFloor:
        case N::kRound:
        case N::kTruncate:
        case N::kCos:
        case N::kSin:
        case N::kSqrt: return one_of("input", n.terms);
        case N::kAvg:
        case N::kMax:
        case N::kMin:
        case N::kMul:
        case N::kAdd:
        case N::kLength: return in("inputs", n.terms);
        case N::kWeighted: return in("distribution", n.terms, true);
        case N::kScore:
            if (n.of_target) {
                const Into there(*this, "target");
                needs(n.target);
            }
            return one_of("fallback", n.terms);
        case N::kStorage: return one_of("fallback", n.terms);
        case N::kEnchantmentLevel: return needs(kEnchantmentLevel);
        case N::kEnvironmentAttribute:
            if (positional(static_cast<u32>(n.value))) needs(kOrigin);
            return;
    }
}

void LootValidation::operator()(const SlotSource& s) {
    if (!pay()) return;
    switch (s.kind) {
        case SlotSource::kNamed:
            return named(named_slot_source(packs_, s.name), loot_registry_name(LootRegistry::kSlotSource), s.name);
        case SlotSource::kRange:
            switch (s.of) {
                case SlotSource::kContainer: return needs(kContainer);
                case SlotSource::kBlockEntity: return needs(kBlockEntity);
                case SlotSource::kTarget: return needs(s.target);
                case SlotSource::kThis: return needs(kThis);
            }
            return;
        case SlotSource::kGroup: return in("terms", s.terms);
        default: return one_of("slot_source", s.terms);  // TransformedSlotSource
    }
}

// LootItemConditionalFunction.validate: nothing of one whose condition cannot pass.
void LootValidation::operator()(const ItemModifier& f) {
    using M = ItemModifier;
    if (!pay()) return;
    if (f.kind == M::kNamed) return named(named_modifier(packs_, f.name), loot_registry_name(LootRegistry::kModifier), f.name);
    if (!can_pass(f.condition)) return;
    switch (f.kind) {
        case M::kSequence: return in("functions", f.terms);
        case M::kModifyContents: return one_of("modifier", f.terms);
        case M::kFiltered:
            for (usize i = 0; i < f.terms.size(); ++i) in(i == 0 && f.has_pass ? "on_pass" : "on_fail", f.terms[i]);
            return;
        case M::kSetContents: return in("entries", f.entries);
        case M::kApplyBonus: return needs(kTool);
        case M::kCopyState: return needs(kBlockState);
        case M::kEnchantedCountIncrease: return needs(kAttacker), in("count", f.number);
        case M::kEnchantRandomly: return needs(f.priced ? kAdditionalCost : 0);
        case M::kEnchantWithLevels: return needs(f.priced ? kAdditionalCost : 0), in("levels", f.number);
        case M::kExplorationMap: return needs(kOrigin);
        case M::kFillPlayerHead: return needs(f.target);
        case M::kSetName:
        case M::kSetLore:
            if (f.for_target) needs(f.target);
            return;
        case M::kCopyName:
        case M::kCopyComponents:
        case M::kCopyCustomData: {
            const u32 from = f.source == M::kOfEntity  ? 1u << static_cast<u32>(f.target)
                             : f.source == M::kOfBlock ? kBlockEntity
                             : f.source == M::kOfTool  ? kTool
                                                       : 0;
            if (f.kind != M::kCopyCustomData) return needs(from);
            const Into there(*this, "source");  // (a provider of its own: ContextNbtProvider)
            return needs(from);
        }
        case M::kSetCount: return in("count", f.number);
        case M::kSetDamage: return in("damage", f.number);
        case M::kSetAmplifier: return in("amplifier", f.number);
        case M::kSetRandomDyes: return in("number_of_dyes", f.number);
        case M::kLimitCount: {
            const Into there(*this, "limit");
            usize i = 0;
            if (f.has_least && i < f.bounds.size()) in("min", f.bounds[i++]);
            if (f.has_most && i < f.bounds.size()) in("max", f.bounds[i]);
            return;
        }
        case M::kSetEnchantments:
            for (const auto& [id, level] : f.each) {
                const Into there(*this, "enchantments", -1, enchantment_name(id), true);
                (*this)(level);
            }
            return;
        case M::kSetStewEffect:
            for (usize i = 0; i < f.each.size(); ++i) {
                const Into there(*this, "effects", static_cast<i64>(i));
                in("duration", f.each[i].second);
            }
            return;
        case M::kSetAttributes:
            for (usize i = 0; i < f.attributes.size(); ++i) {
                const Into there(*this, "modifiers", static_cast<i64>(i));
                in("amount", f.attributes[i].amount);
            }
            return;
        case M::kSetCustomModelData: return in("floats", f.list[0].numbers, true), in("colors", f.list[3].numbers, true);
        default: return;
    }
}

void LootValidation::operator()(const LootEntry& e) {
    using E = LootEntry;
    if (!pay()) return;
    const bool several = e.kind == E::kAlternatives || e.kind == E::kSequence || e.kind == E::kGroup;
    // LootPoolEntryContainer.validate, and behind it UniformContainerBase's, which looks at the modifier whatever the condition
    // says: only one that has others in it passes its own over.
    if (can_pass(e.condition) || !several) one_of("modifier", e.modifier);
    in("value", e.tables);
    one_of("slot_source", e.slots);
    in("children", e.children);
}

void LootValidation::operator()(const LootTable& t) {
    if (!pay()) return;
    if (!t.name.empty()) return named(named_loot_table(packs_, t.name), loot_registry_name(LootRegistry::kTable), t.name);
    for (usize i = 0; i < t.pools.size(); ++i) {
        const LootPool& p = t.pools[i];
        const Into there(*this, "pools", static_cast<i64>(i));
        if (!can_pass(p.condition)) continue;
        one_of("modifier", p.modifier);
        in("entries", p.entries);
        in("rolls", p.rolls), in("bonus_rolls", p.bonus_rolls);
    }
    one_of("modifier", t.modifier);
}

}  // namespace server
