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

#include <functional>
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

namespace packs {
class Allowance;  // server/packs/allowance.hpp
}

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

class LootValidation;

// What is known of what one version of the packs has a name for: each is gone through once for each set of keys, however many
// lines name it and however often - one of a few hundred kilobytes is a quarter of a million conditions, and a command block may
// name it a thousand times in a line that is read anew with every tick. Whoever reads lines against these packs has one of these
// (cmd::Registry), and it is that thread's.
class KnownLoot {
  public:
    // `may`: whoever reads packs pays for each step that is done here, and for what is kept. Null: nobody asks.
    explicit KnownLoot(packs::Allowance* may = nullptr) : may_(may) {}
    // The packs whose names these are; where they are others than before, nothing is known of them.
    void of(const packs::Library* packs);

  private:
    friend class LootValidation;
    friend struct LootLine;
    // Boolean: what a condition is whoever asks, in this context.
    enum class Always : u8 { kUnknown, kTrue, kFalse };
    struct Key {
        const void* what;
        u32 allowed;
        bool operator==(const Key&) const = default;
    };
    struct Hash {
        usize operator()(const Key& k) const {
            return std::hash<const void*>{}(k.what) ^ static_cast<usize>(k.allowed * 0x9E3779B97F4A7C15);
        }
    };
    struct One {
        i64 cost = 0;           // what whoever names it pays, itself and all it names in turn, as often as it does
        std::string wrong;      // from where it is named on: ".pools[0].rolls: ..."; empty: it is good
        bool too_dear = false;  // ...more than whoever asked first had for one
        bool weighed = false;
        Always always = Always::kUnknown;  // of a condition, if it is `weighed`
    };

    packs::Allowance* may_;
    const packs::Library* packs_ = nullptr;
    u32 version_ = 0;
    std::unordered_map<Key, One, Hash> all_;
};

// What one line may ask, over all its arguments and stages.
struct LootLine {
    // Of one that has a name, by itself: twice what a line may do with one (LootWork: whoever costs more is not taken,
    // loot_problems), for a condition may be gone through twice, once for what is in it and once for what it always is. And of a
    // line: one of those, and as much again.
    static constexpr i64 kMostOfOne = 2 * kWorkOfALine, kMost = kMostOfOne + kWorkOfALine;
    i64 left = kMost, of_one = kMostOfOne;
    std::unordered_set<KnownLoot::Key, KnownLoot::Hash> paid;  // what it has named: that is paid for once
};

class LootValidation {
  public:
    // `allowed`: the keys there are. `packs`: whose names it may name, beside the jar's (null: none). `most`: how much is looked
    // at. (What is named is looked at once, however many of those that are handed to one of these name it: so all tables of a
    // pack that are of one type are gone through in the time of what they are - loot_problems.)
    LootValidation(u32 allowed, const packs::Library* packs, i64 most = LootLine::kMost)
        : LootValidation(allowed, packs, own_known_, own_line_) {
        own_line_.left = own_line_.of_one = most;
    }
    // ...as a part of what a line asks, by whoever keeps what is known of names.
    LootValidation(u32 allowed, const packs::Library* packs, KnownLoot& known, LootLine& line)
        : allowed_(allowed), packs_(packs), known_(known), line_(line), left_(&line.left) {
        known_.of(packs);
    }
    LootValidation(const LootValidation&) = delete;
    LootValidation& operator=(const LootValidation&) = delete;

    void operator()(const LootTable& t);
    void operator()(const LootCondition& c);
    void operator()(const ItemModifier& f);
    void operator()(const LootNumber& n);
    void operator()(const SlotSource& s);

    // Validatable.validateIfConditionCanPass, of one that may be left out: looked at, and whether anything can make it true.
    bool can_pass(const std::vector<LootCondition>& c);

    bool good() const { return why_.empty() && !too_much_; }
    // The first thing that is wrong, as ProblemReporter.Collector.getReport has it: " at {minecraft:blocks/coal_ore@
    // minecraft:loot_table}.pools[0].entries[0]...: Parameters [<parameter minecraft:tool>] are not provided in this context".
    // (Vanilla goes on, and says all there is; its lines stand in the order of a hash map, and its warnings are among them. And
    // of what a tag brought it names the tag.) Or that it is more than a line may ask, which vanilla does not know.
    std::string why() const { return too_much_ ? "It is more than one line may ask for" : " at " + why_; }

  private:
    using Always = KnownLoot::Always;
    // Where it is: ProblemReporter.PathElement, one behind the other as far as this has gone.
    struct At {
        const At* up;
        std::string_view field;
        i64 index = -1;
        std::string_view key = {};
        bool bare = false;  // what stands there by a name is not said to ("list.get(i).value().validate(...)")
    };
    struct Into {
        LootValidation& v;
        const At at;
        Into(LootValidation& in, std::string_view field, i64 index = -1, std::string_view key = {}, bool bare = false)
            : v(in), at{in.at_, field, index, key, bare} {
            v.at_ = &at;
        }
        ~Into() { v.at_ = at.up; }
        Into(const Into&) = delete;
        Into& operator=(const Into&) = delete;
    };
    // Something with a name, gone through by itself: what comes of it must not hang on who was the first to ask.
    struct Aside;

    Always always(const LootCondition& c);

    void operator()(const LootEntry& e);
    void operator()(const LootRange& r);
    template <class T>
    void in(std::string_view field, const T& what) {
        const Into there(*this, field);
        (*this)(what);
    }
    template <class T>
    void in(std::string_view field, const std::vector<T>& all, bool bare = false) {
        for (usize i = 0; i < all.size(); ++i) {
            const Into there(*this, field, static_cast<i64>(i), {}, bare);
            (*this)(all[i]);
        }
    }
    template <class T>
    void one_of(std::string_view field, const std::vector<T>& all) {  // ...of what may be left out
        if (!all.empty()) in(field, all[0]);
    }
    void needs(u32 keys);
    void needs(LootTarget of) { needs(1u << static_cast<u32>(of)); }
    void no(std::string what);
    std::string path() const;
    bool pay(i64 n = 1);
    // Validatable.validateHolder of what is named.
    template <class T>
    void named(const T* what, std::string_view registry, std::string_view name);
    template <class T>
    const KnownLoot::One& known(const T& what);

    u32 allowed_;
    const packs::Library* packs_;
    KnownLoot own_known_;
    LootLine own_line_;
    KnownLoot& known_;
    LootLine& line_;
    i64* left_;  // the line's, or that of what is gone through aside
    const At* at_ = nullptr;
    std::string why_;
    bool too_much_ = false;
    // How many names deep: as far as anything follows them (LootContext::kMostNames), which does nothing with what is behind
    // that. (So what is known of a chain of more names than that is known from where it was first asked.)
    u32 names_ = 0;
};

}  // namespace server
