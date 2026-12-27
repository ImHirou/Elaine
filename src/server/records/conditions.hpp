// SPDX-License-Identifier: GPL-3.0-or-later
// What a criterion of an advancement asks (docs/conventions/records.md, "Triggers"): the predicates of
// net.minecraft.advancements.predicates, and the loot conditions around them, that the jar's own advancements use - over the rows
// tools/mcgen/gen_criteria.py makes of them (`table`), which say of every kind of condition what it means. The advancements of a
// world whose packs touch them have rows of their own, of the same kinds (server/records/asks.hpp); what a row cannot say is
// beside them (cond::kBeside), and is asked of what its codec made of it (server/items/predicates.hpp).
//
// Who is asked about is a row of a World's: the game's (Game::Criteria::World, criteria.cpp) or a test's. A World answers
//
//   u32 type(row), bool living(row)      its entity type; LivingEntity
//   bool young(row), u32 variant(row)    isBaby; its variant's id
//   void at(row, double (&)[3])          where it is...
//   void player_at(double (&)[3])        ...and where the player is whose criterion it is
//   u32 dimension()
//   const ItemStack& worn(row, slot)     equip::kHead ...
//   bool in_biome(row, set), bool in_structure(row, set), bool stands_on(row, set), bool looks_at(row, set)
//   u32 vehicle(row)                     what it sits on
//   bool any_passenger(row, f)           f(row) of one of those that sit on it
//   i32 fires(row)                       below nought: it is no bolt of lightning
//   u32 row_of(slot)                     of a DamageSource's; kNobody: nobody, or gone
//   u32 block(pos), bool biome_at(pos, set), bool smoke_is(pos, wanted)
//   bool beside(i, row), beside_gone(i, type), beside_at(i, pos, tool); LootWork* work()
//
// and each is asked only what the one before has not said no to. Nobody (kNobody) is null in vanilla: of null every predicate of
// an entity says no (EntityPredicate.matches: "if (entity == null) return false"), and a trigger that may come without one says
// so itself, whichever way round it is asked (BredAnimalsTrigger: "child == null", EffectsChangedTrigger: "source == null").
#pragma once

#include <algorithm>
#include <cmath>
#include <span>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "entity/damage.hpp"
#include "item/stack.hpp"
#include "proto/packets.hpp"
#include "world/chunk.hpp"

#include PROTO_GEN_CRITERIA_HPP

namespace server {
struct LootWork;  // server/items/loot_context.hpp
}

namespace server::criteria {

namespace table = proto::gen::criteria;
namespace field = proto::gen::criteria::field;
namespace cond = proto::gen::criteria::cond;

inline constexpr u32 kNobody = ~0u;

struct Beside;  // server/records/asks.hpp

// Where the rows are: the program's, or a data pack's (asks.hpp: Made).
struct Rows {
    const table::Cond* conds = nullptr;
    const u16* refs = nullptr;
    const table::Set* sets = nullptr;
    const table::Span* spans = nullptr;
    const table::Range* ranges = nullptr;
    const std::string_view* names = nullptr;  // kTable, kNamed: what a loot table, a recipe is called
    const table::Term* terms = nullptr;
    const table::Criterion* criteria = nullptr;
    // ---- what a criterion is found by: its trigger, an item, a biome (docs/conventions/records.md, "Triggers")...
    const u32* trigger_first = nullptr;
    const u16* of_trigger = nullptr;
    const u32* item_first = nullptr;
    const u16* of_item = nullptr;
    std::span<const u32> biome_first =
        {};  // (the jar's by the jar's biomes: a pack may bring more, and say nothing of advancements)
    const u16* of_biome = nullptr;
    // ...inventory_changed of one stack that may be of any item (none of the jar's)...
    std::span<const u16> of_any_item = {};
    // ...a recipe: by its number, one at the most; or by its name, sorted, those from recipe_first[i] on to where the next begin.
    const u16* of_recipe = nullptr;
    std::span<const std::string_view> recipes = {};
    const u32* recipe_first = nullptr;
    const u16* of_named_recipe = nullptr;
    // ...those that ask nothing but which advancements the player has, by the trigger; null: there are none (none of the jar's).
    // Whether they are met can change with its advancements alone, so until then they are asked once (Advancements::to_be_asked).
    const u64* asked_about = nullptr;  // a bit an advancement: some criterion asks whether somebody has made it
    const u32* advanced_first = nullptr;
    const u16* of_advanced = nullptr;
    u32 entered = 0;  // a set: the states any criterion of enter_block asks for
    const Beside* beside = nullptr;
};
extern const Rows kOwn;  // the program's
// This thread's, beside advancement::t_tables and with it.
extern constinit thread_local const Rows* t_rows;
inline const Rows& rows() { return *t_rows; }

inline const table::Cond& cond_at(u32 which) { return rows().conds[which]; }
inline std::span<const table::Term> terms_of(u32 criterion) {
    const table::Criterion& c = rows().criteria[criterion];
    return {rows().terms + c.first, c.terms};
}

// ---- sets and ranges
inline bool in(u32 set, u32 id) {
    const table::Set& s = rows().sets[set];
    const table::Span* const spans = rows().spans + s.first;
    for (u32 i = 0; i < s.n; ++i)
        if (id <= spans[i].hi) return id >= spans[i].lo;
    return false;
}
// Whether `f(id)` holds for one of a set.
template <class F>
bool any_of_set(u32 set, F&& f) {
    const table::Set& s = rows().sets[set];
    const table::Span* const spans = rows().spans + s.first;
    for (u32 i = 0; i < s.n; ++i)
        for (u32 id = spans[i].lo; id <= spans[i].hi; ++id)
            if (f(id)) return true;
    return false;
}
// MinMaxBounds.matches: "min.isPresent() && min.get() > value -> no; max.isPresent() && max.get() < value -> no". (What is no
// number is in every range, as it is there.)
inline bool within(u32 range, double value) {
    const table::Range& r = rows().ranges[range];
    return !(r.min > value) && !(r.max < value);
}

// ---- kAll, kAny and kNot, of whatever their parts are asked of: CompositeLootItemCondition, InvertedLootItemCondition - and a
// predicate with several fields, all of which have to hold. Any other condition is `one`'s to answer.
template <class One>
bool asked(u32 which, const One& one) {
    const table::Cond& c = cond_at(which);
    switch (c.kind) {
        case cond::kAll:  // (of none: it is so)
            for (u32 i = 0; i < c.n; ++i)
                if (!asked(rows().refs[c.a + i], one)) return false;
            return true;
        case cond::kAny:  // (of none: it is not)
            for (u32 i = 0; i < c.n; ++i)
                if (asked(rows().refs[c.a + i], one)) return true;
            return false;
        case cond::kNot: return !asked(c.a, one);
        default: return one(c);
    }
}

// DistancePredicate.matches(x0, y0, z0, x1, y1, z1), in the one way of measuring that `c` names: in floats, and against the
// squares of what is asked but for the height.
inline bool far(const table::Cond& c, const double (&from)[3], const double (&to)[3]) {
    const float x = static_cast<float>(from[0] - to[0]), y = static_cast<float>(from[1] - to[1]),
                z = static_cast<float>(from[2] - to[2]);
    if (c.n == 0) return within(c.a, static_cast<double>(std::fabs(y)));
    if (UNLIKELY(c.n > 2)) return within(c.a, static_cast<double>(std::fabs(c.n == 3 ? x : z)));
    return within(c.a, static_cast<double>(c.n == 1 ? x * x + z * z : x * x + y * y + z * z));
}

// ---- of a stack: ItemPredicate.test. `work`: what is paid for what no row says (LootWork); null: nobody counts it.
bool of_stack(u32 which, const item::ItemStack& stack, LootWork* work = nullptr);
// What a component is to be, exactly (DataComponentExactPredicate): the value as a stack has it. Empty: it cannot be read.
std::span<const u8> exact_value(u32 component);

// ---- of a recipe or a loot table, by its name
inline bool of_name(u32 which, std::string_view name) {
    return asked(which, [&](const table::Cond& c) { return rows().names[c.a] == name; });
}
inline bool of_dimension(u32 which, u32 dimension) {
    return asked(which, [&](const table::Cond& c) { return c.n == dimension; });
}

// Level.structureManager().getStructureWithPieceAt(pos, structures).isValid(), of the boxes the chunk keeps
// (worldgen/spawn_boxes.hpp). `x`, `z`: within the chunk.
inline bool in_piece(std::span<const world::StructureBox> boxes, u32 structures, u32 x, i32 y, u32 z) {
    return std::any_of(boxes.begin(), boxes.end(), [&](const world::StructureBox& b) {
        return !b.whole() && in(structures, b.structure()) && b.contains(x, y, z);
    });
}

// ---- of an entity: EntityPredicate.matches(level, the player's position, entity)
template <class World>
bool of_entity(const World& w, u32 which, u32 row) {
    if (row == kNobody) return false;
    return asked(which, [&](const table::Cond& c) {
        switch (c.kind) {
            case cond::kType: return in(c.a, w.type(row));
            // EntityFlagsPredicate: "isBaby.isPresent() && entity instanceof LivingEntity living && living.isBaby() !=
            // isBaby.get()" is what says no: so what does not live is as young as it is asked.
            case cond::kBaby: return !w.living(row) || w.young(row) == (c.n != 0);
            case cond::kVariant:
                return w.type(row) == c.a && w.variant(row) == c.b;  // DataComponentGetter.get: null, of any other
            case cond::kHeight: {
                double at[3];
                w.at(row, at);
                return within(c.a, at[1]);
            }
            case cond::kDimension: return w.dimension() == c.n;
            case cond::kFar: {  // DistanceToPlayerPredicate
                double from[3], at[3];
                w.player_at(from), w.at(row, at);
                return far(c, from, at);
            }
            case cond::kBiome: return w.in_biome(row, c.a);
            case cond::kStructure: return w.in_structure(row, c.a);
            case cond::kStandsOn: return w.stands_on(row, c.a);
            // EntityEquipmentPredicate: "if (!(entity instanceof LivingEntity)) return false"
            case cond::kWears: return w.living(row) && of_stack(c.a, w.worn(row, c.n), w.work());
            case cond::kVehicle: return of_entity(w, c.a, w.vehicle(row));
            case cond::kPassenger: return w.any_passenger(row, [&](u32 who) { return of_entity(w, c.a, who); });
            case cond::kLooksAt: return w.looks_at(row, c.a);
            case cond::kFires: {  // LightningBoltPredicate: "if (!(entity instanceof LightningBolt)) return false"
                const i32 lit = w.fires(row);
                return lit >= 0 && within(c.a, static_cast<double>(lit));
            }
            // PlayerPredicate.AdvancementDonePredicate, AdvancementCriterionsPredicate: of a player
            case cond::kDone: return w.has_made(row, c.a, c.n != 0);
            case cond::kMet: return w.has_met(row, c.a, c.n != 0);
            case cond::kBeside: return w.beside(c.a, row);
            default: return false;
        }
    });
}

// ...and of one that is there no more, of which nothing is left to ask but what it was: its type - and what no row says is asked
// of somebody who has nothing (a predicate of its health, its name, where it is, finds none).
template <class World>
bool of_gone(const World& w, u32 which, u32 type) {
    return asked(which, [&](const table::Cond& c) {
        return c.kind == cond::kType     ? in(c.a, type)
               : c.kind == cond::kBeside ? w.beside_gone(c.a, type)
                                         : c.kind == cond::kBaby;  // (what does not live is as it is asked)
    });
}

// ---- of a hit: DamagePredicate.matches, and DamageSourcePredicate's, which has nothing but the source
struct Hit {
    const entity::DamageSource& source;
    float dealt = 0.0f;
    bool blocked = false;
    float taken = 0.0f;
};
template <class World>
bool of_hit(const World& w, u32 which, const Hit& hit) {
    return asked(which, [&](const table::Cond& c) {
        switch (c.kind) {
            case cond::kDamageTag: return hit.source.is(u64{1} << c.a) == (c.n != 0);  // TagPredicate
            case cond::kDirect: return of_entity(w, c.a, w.row_of(hit.source.direct));
            case cond::kBlocked: return hit.blocked == (c.n != 0);
            case cond::kDealt: return within(c.a, static_cast<double>(hit.dealt));
            case cond::kTaken: return within(c.a, static_cast<double>(hit.taken));
            case cond::kDamageType: return in(c.a, hit.source.type) == (c.n != 0);
            case cond::kCause: return of_entity(w, c.a, w.row_of(hit.source.cause));
            case cond::kIsDirect: return (hit.source.cause == hit.source.direct) == (c.n != 0);
            default: return false;
        }
    });
}

// ---- of a block's place, and what was done there with what: LocationCheck, MatchBlock and MatchTool, of a LootContext whose
// ORIGIN is the middle of the block (`pos`), whose BLOCK_STATE is the state that is there now, and whose TOOL is `tool`.
template <class World>
bool of_place(const World& w, u32 which, const proto::BlockPos& pos, const item::ItemStack& tool) {
    return asked(which, [&](const table::Cond& c) {
        switch (c.kind) {
            case cond::kTool: return of_stack(c.a, tool, w.work());
            case cond::kBlockAt: {
                const auto off = [&](u32 axis) { return static_cast<i32>(c.b >> 4 * axis & 15) - 8; };
                return in(c.a, w.block({pos.x + off(0), pos.y + off(1), pos.z + off(2)}));
            }
            case cond::kBiomeAt: return w.biome_at(pos, c.a);
            case cond::kSmokeAt: return w.smoke_is(pos, c.n != 0);
            case cond::kBeside: return w.beside_at(c.a, pos, tool);
            default: return false;
        }
    });
}

// ---- of the lists some triggers are called with
// "for (predicate : predicates) { found = false; for (iterator = remaining.iterator(); ...) if (predicate.test(iterator.next()))
// { iterator.remove(); found = true; break; } if (!found) return false; }": each of a criterion's terms of `of` takes one of the
// `n` there are for itself, the first that is left and is so: `is(condition, i)`. (There are never more than so many: what lies
// in a grid or a furnace, what one arrow has gone through.)
inline constexpr usize kMostToTake = 256;
template <class Is>
bool each_takes_one(std::span<const table::Term> terms, u8 of, usize n, Is&& is) {
    u64 taken[kMostToTake / 64] = {};
    n = std::min(n, kMostToTake);
    for (const table::Term& t : terms) {
        if (t.field != of) continue;
        usize i = 0;
        while (i < n && ((taken[i / 64] >> i % 64 & 1) || !is(t.cond, i))) ++i;
        if (i == n) return false;
        taken[i / 64] |= 1ull << i % 64;
    }
    return true;
}

// ---- which criteria there are to ask
// Those of a trigger - but for those that are found by what they ask for: an item, a biome, a recipe.
inline std::span<const u16> of_trigger(u32 trigger) {
    const Rows& r = rows();
    return {r.of_trigger + r.trigger_first[trigger], r.of_trigger + r.trigger_first[trigger + 1]};
}
inline std::span<const u16> of_item(u32 item) {
    const Rows& r = rows();
    return {r.of_item + r.item_first[item], r.of_item + r.item_first[item + 1]};
}
inline std::span<const u16> of_biome(u32 biome) {
    const Rows& r = rows();
    if (UNLIKELY(usize{biome} + 1 >= r.biome_first.size())) return {};
    return {r.of_biome + r.biome_first[biome], r.of_biome + r.biome_first[biome + 1]};
}
// ...of any, those that ask for the player's advancements alone.
inline std::span<const u16> of_advanced(u32 trigger) {
    const Rows& r = rows();
    if (LIKELY(!r.of_advanced)) return {};
    return {r.of_advanced + r.advanced_first[trigger], r.of_advanced + r.advanced_first[trigger + 1]};
}
// ...of recipe_unlocked, by the recipe: its number, or what it is called.
std::span<const u16> of_recipe(u32 recipe, std::string_view id);

// Those that one event has met, to be awarded when all have been asked: "if (listeners == null) listeners = Lists.newArrayList();
// listeners.add(listener)" - and then, in the order they were come upon, "for (listener : listeners) listener.run(advancements)".
struct Met {
    u16 which[table::kMost];
    u32 count = 0;
    std::vector<u16> more;  // (all of them, where a pack has more than one event of the jar's can meet)
    void add(u16 criterion) {
        if (UNLIKELY(count == table::kMost)) {
            if (more.empty()) more.assign(which, which + count);
            more.push_back(criterion);
            return;
        }
        which[count++] = criterion;
    }
    // The order vanilla comes upon them in: they are found here by other lists than its one.
    std::span<const u16> in_order() {
        const std::span<u16> all = LIKELY(more.empty()) ? std::span<u16>(which, count) : std::span<u16>(more);
        if (UNLIKELY(all.size() > 1))
            std::sort(all.begin(), all.end(), [of = rows().criteria](u16 a, u16 b) { return of[a].order < of[b].order; });
        return all;
    }
};

// ---- inventory_changed: InventoryChangeTrigger
// `listening(criterion)`: is it still to be met? A stack that is found in a slot where another was meets every criterion that
// asks for its item alone and is still open: nothing about it has to be asked. (Of a stack that is gone it is air's, which has
// none.) A pack's may ask more than that, of the stack and of whose it is (`asks`), and need not say of what item it is:
// `rest(criterion)`.
template <class Listening, class Rest>
void of_changed(const item::ItemStack& changed, const Listening& listening, const Rest& rest, Met& met) {
    for (const u16 c : of_item(changed.item()))
        if (UNLIKELY(listening(c)) && (LIKELY(!rows().criteria[c].asks) || rest(c))) met.add(c);
    if (UNLIKELY(!rows().of_any_item.empty()) && !changed.empty())
        for (const u16 c : rows().of_any_item)
            if (listening(c) && rest(c)) met.add(c);
}
// Those that ask for more than one stack: for several at once, or for how many slots have any, are full, are empty. `all`: the
// inventory's slots (Inventory.getContainerSize: what is worn and the off hand with them). Whatever changed, they are asked of
// all of it. (What is asked of the one that changed, and of the player, is whoever's that calls it: field::kItem,
// field::kPlayer.)
bool of_inventory(u32 criterion, std::span<const item::ItemStack> all, LootWork* work = nullptr);

}  // namespace server::criteria
