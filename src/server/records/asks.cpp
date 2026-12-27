// SPDX-License-Identifier: GPL-3.0-or-later
// What a pack's criterion asks, read and made into rows (server/records/asks.hpp). From the 26.3 jar: Criterion's codec, and of
// each class of net.minecraft.advancements.triggers its TriggerInstance.CODEC; DamagePredicate's. What a row means is said once,
// in server/records/conditions.hpp; which of what is asked fits one is said here, and `tests/unit/packs/advancements_test.cpp`
// holds it to the rows that tools/mcgen/gen_criteria.py makes of the jar's.
#include "server/records/asks.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <tuple>

#include "item/stack.hpp"
#include "server/dimensions.hpp"
#include "server/items/jar_loot.hpp"
#include "server/packs/allowance.hpp"
#include "server/records/advancements.hpp"
#include "world/block.hpp"
#include "worldgen/spawn_boxes.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server::criteria {

namespace {

namespace component = proto::gen::component;
namespace type = proto::gen::entity_type;
using E = EntityFilter;

constexpr u32 kBabyFlag = 6;                                      // (EntityFlagsPredicate's, by its codec's order: Part::flag)
constexpr u32 kAcross = 1, kInAll = 2, kAlongX = 3, kAlongZ = 4;  // cond::kFar: `n`
constexpr u32 kHere = 0x888;                                      // cond::kBlockAt: no way off
constexpr u64 kStateSteps = 2;                                    // of an Allowance: a state held against a predicate

// Whether a condition is one that is named, or has a number that is: what it leans on is not in the file. (It is no deeper than
// LootReading::kDeepest.)
bool names_one(const LootNumber& n) {
    return n.kind == LootNumber::kNamed || !n.conditions.empty() ||
           std::any_of(n.terms.begin(), n.terms.end(), [](const LootNumber& t) { return names_one(t); });
}
bool names_one(const LootCondition& c) {
    const auto ends = [](const LootRange& r) {
        return std::any_of(r.ends.begin(), r.ends.end(), [](const LootNumber& n) { return names_one(n); });
    };
    return c.kind == LootCondition::kNamed || names_one(c.number) || ends(c.range) ||
           std::any_of(c.scores.begin(), c.scores.end(), [&](const auto& s) { return ends(s.second); }) ||
           std::any_of(c.terms.begin(), c.terms.end(), [](const LootCondition& t) { return names_one(t); });
}

LootCondition of_entity_filter(EntityFilter&& f) {
    LootCondition c;
    c.kind = LootCondition::kEntityProperties;
    c.target = LootTarget::kThis;
    c.any = false;
    c.entity.push_back(std::move(f));
    return c;
}

// Whether a predicate of a place asks for nothing, or for nothing more.
bool nothing_left(const LocationFilter& l) {
    return l.position[0].any() && l.position[1].any() && l.position[2].any() && l.any_biome && l.any_structure &&
           l.any_dimension && l.smokey < 0 && l.sees_sky < 0 && !l.has_light && l.block.empty() && l.fluid.empty();
}

// An entity's variant, which the entity table has: of which type it is.
u32 type_of_variant(u32 component) {
    switch (component) {
        case component::kCatVariant: return type::kCat;
        case component::kWolfVariant: return type::kWolf;
        case component::kFrogVariant: return type::kFrog;
        default: return ~0u;
    }
}

}  // namespace

// ---------------------------------------------------------------------------- rows

u32 Maker::cond(u32 kind, u32 n, u32 a, u32 b) {
    const table::Cond c{static_cast<u8>(kind), static_cast<u8>(n), static_cast<u16>(a), static_cast<u16>(b)};
    const auto [at, is_new] = conds_.try_emplace(c, static_cast<u32>(made_.conds.size()));
    if (is_new) made_.conds.push_back(c);
    full_ |= made_.conds.size() > kMostRows;
    return at->second;
}

// What it costs to ask (gen_criteria.Compiler.cost).
u32 Maker::cost(u32 which) const {
    const table::Cond& c = made_.conds[which];
    u32 most = cond::kCost[c.kind];
    switch (c.kind) {
        case cond::kAll:
        case cond::kAny:
            for (u32 i = 0; i < c.n; ++i) most = std::max(most, cost(made_.refs[c.a + i]));
            return most;
        case cond::kNot:
        case cond::kDirect:
        case cond::kCause:
        case cond::kWears:
        case cond::kVehicle:
        case cond::kPassenger:
        case cond::kTool: return std::max(most, cost(c.a));
        default: return most;
    }
}

u32 Maker::together(u32 kind, std::vector<u32> conds) {
    if (conds.size() == 1) return conds[0];
    std::stable_sort(conds.begin(), conds.end(), [&](u32 a, u32 b) { return cost(a) < cost(b); });
    // (Of more than a row has room for: so many at a time.)
    constexpr usize kMostTogether = 255;
    while (conds.size() > kMostTogether) {
        std::vector<u32> lots;
        for (usize i = 0; i < conds.size(); i += kMostTogether) {
            const auto from = conds.begin() + static_cast<std::ptrdiff_t>(i);
            lots.push_back(together(kind, {from, from + static_cast<std::ptrdiff_t>(std::min(kMostTogether, conds.size() - i))}));
        }
        conds = std::move(lots);
    }
    if (conds.empty()) return cond(kind);
    const u32 n = static_cast<u32>(conds.size());
    const auto [at, is_new] = runs_.try_emplace(conds, static_cast<u32>(made_.refs.size()));
    if (is_new) made_.refs.insert(made_.refs.end(), conds.begin(), conds.end());
    full_ |= made_.refs.size() > kMostRows;
    return cond(kind, n, at->second);
}

u32 Maker::set_of(std::vector<u32> members) {
    may_.step(members.size());  // (a tag is a word in the file, and may be a thousand blocks)
    std::sort(members.begin(), members.end());
    members.erase(std::unique(members.begin(), members.end()), members.end());
    if (members.empty()) return kNever;
    std::vector<table::Span> spans;
    for (const u32 id : members) {
        if (!spans.empty() && spans.back().hi + 1u == id)
            spans.back().hi = static_cast<u16>(id);
        else
            spans.push_back({static_cast<u16>(id), static_cast<u16>(id)});
    }
    std::vector<u32> key;
    for (const table::Span& s : spans) key.push_back(u32{s.lo} << 16 | s.hi);
    const auto [at, is_new] = sets_.try_emplace(std::move(key), static_cast<u32>(made_.sets.size()));
    if (is_new) {
        made_.sets.push_back({static_cast<u16>(made_.spans.size()), static_cast<u16>(spans.size())});
        made_.spans.insert(made_.spans.end(), spans.begin(), spans.end());
    }
    full_ |= made_.sets.size() > kMostRows || made_.spans.size() > kMostRows;
    return at->second;
}
u32 Maker::of_set(u32 kind, std::vector<u32> members, u32 n, u32 b) {
    const u32 set = set_of(std::move(members));
    return set == kNever ? cond(cond::kAny) : cond(kind, n, set, b);  // (of nothing: it never is)
}

u32 Maker::range(const Bounds& b, bool square) {
    // (Of a distance the squares: matchesSqr.)
    const double lo = !b.has_min ? -__builtin_inf()
                      : square   ? b.min * b.min
                                 : b.min,
                 hi = !b.has_max ? __builtin_inf()
                      : square   ? b.max * b.max
                                 : b.max;
    const auto [at, is_new] =
        ranges_.try_emplace({std::bit_cast<u64>(lo), std::bit_cast<u64>(hi)}, static_cast<u32>(made_.ranges.size()));
    if (is_new) made_.ranges.push_back({lo, hi});
    full_ |= made_.ranges.size() > kMostRows;
    return at->second;
}

u32 Maker::called(std::string_view name) {
    auto at = names_.find(name);
    if (at == names_.end()) {
        at = names_.emplace(name, static_cast<u32>(made_.called.size())).first;
        made_.called.emplace_back(name);
        full_ |= made_.called.size() > kMostRows;
    }
    return at->second;
}

u32 Maker::beside(LootCondition&& c) {
    names_conditions_ |= names_one(c);
    std::vector<LootCondition>& all = made_.beside.conditions;
    all.push_back(std::move(c));
    full_ |= all.size() > kMostRows;
    return cond(cond::kBeside, 0, static_cast<u32>(all.size() - 1));
}

bool Maker::states_of(const BlockFilter& f, bool air, std::vector<u32>& out) {
    if (f.has_nbt || !f.components.empty()) return false;
    const auto look = [&](u32 first, u32 end) {
        for (u32 s = first; s < end; ++s) {
            if (!f.matches_state(static_cast<world::BlockState>(s))) continue;
            if (!air && world::is_air(static_cast<world::BlockState>(s))) return false;
            out.push_back(s);
        }
        return true;
    };
    constexpr u32 kStates = proto::gen::block::kStateCount;
    if (f.any_block) {
        may_.step(kStates * kStateSteps);
        return look(0, kStates);
    }
    for (const u16 block : f.blocks) {
        const u32 first = world::block_info(block).first_state, end = first + world::block_info(block).state_count;
        may_.step((end - first) * kStateSteps);
        if (!look(first, end)) return false;
    }
    return true;
}

// ---- a predicate of somebody, part by part: what is left of one behind its rows stays one
u32 Maker::fold(EntityFilter&& f) {
    std::vector<u32> all;
    EntityFilter rest;
    for (E::Part& p : f.parts) {
        const auto keep = [&] { rest.parts.push_back(std::move(p)); };
        switch (p.kind) {
            case E::kType: all.push_back(of_set(cond::kType, {p.types.begin(), p.types.end()})); break;
            case E::kLocation: {
                LocationFilter& l = p.location[0];
                if (!l.position[1].any()) all.push_back(cond(cond::kHeight, 0, range(l.position[1])));
                l.position[1] = {};
                if (!l.any_dimension) {
                    const u32 d = dimension_named(l.dimension);
                    all.push_back(d == kNoDimension ? cond(cond::kAny) : cond(cond::kDimension, d));
                }
                l.any_dimension = true;
                if (!l.any_biome) all.push_back(of_set(cond::kBiome, {l.biomes.begin(), l.biomes.end()}));
                l.any_biome = true;
                if (!l.any_structure) {
                    for (const u16 s : l.structures)
                        if (!worldgen::keeps_spawn_boxes(s)) not_kept_.push_back(s);
                    all.push_back(of_set(cond::kStructure, {l.structures.begin(), l.structures.end()}));
                }
                l.any_structure = true;
                if (!nothing_left(l)) keep();
                break;
            }
            case E::kSteppingOn: {
                LocationFilter& l = p.location[0];
                std::vector<u32> states;
                if (!l.block.empty() && states_of(l.block[0], false, states)) {
                    all.push_back(of_set(cond::kStandsOn, std::move(states)));
                    l.block.clear();
                    if (nothing_left(l)) break;
                }
                keep();
                break;
            }
            case E::kDistance: {
                const DistanceFilter& d = p.distance;
                for (const auto& [bounds, axis] :
                     {std::pair(&d.y, 0u), {&d.horizontal, kAcross}, {&d.absolute, kInAll}, {&d.x, kAlongX}, {&d.z, kAlongZ}})
                    if (!bounds->any()) all.push_back(cond(cond::kFar, axis, range(*bounds, axis == kAcross || axis == kInAll)));
                break;
            }
            case E::kFlags: {
                if (p.flag[kBabyFlag] >= 0) all.push_back(cond(cond::kBaby, p.flag[kBabyFlag] != 0));
                p.flag[kBabyFlag] = -1;
                if (std::any_of(std::begin(p.flag), std::end(p.flag), [](i8 is) { return is >= 0; })) keep();
                break;
            }
            case E::kEquipment:
                for (auto& [slot, item] : p.equipment) all.push_back(cond(cond::kWears, slot, fold(std::move(item))));
                // (Of nothing it asks whether it lives: "if (!(entity instanceof LivingEntity)) return false".)
                if (p.equipment.empty()) keep();
                break;
            case E::kVehicle: all.push_back(cond(cond::kVehicle, 0, fold(std::move(p.other[0])))); break;
            case E::kPassenger: all.push_back(cond(cond::kPassenger, 0, fold(std::move(p.other[0])))); break;
            case E::kComponents: {
                std::erase_if(p.components.exact, [&](const auto& c) {
                    const u32 of = type_of_variant(c.first);
                    if (of == ~0u) return false;
                    proto::Reader in(c.second.data(), c.second.size());
                    const u32 variant = in.varint();
                    if (!in.done() || variant > kMostRows) return false;
                    all.push_back(cond(cond::kVariant, 0, of, variant));
                    return true;
                });
                if (!p.components.empty()) keep();
                break;
            }
            case E::kPlayer: {
                // (Which of them it has made: by the names yet, `finish` has the numbers. One of which nothing is asked but that
                // there is such an advancement stays as it is.)
                const bool by_number =
                    !p.advancements.empty() && std::all_of(p.advancements.begin(), p.advancements.end(),
                                                           [](const auto& a) { return !a.by_criteria || !a.criteria.empty(); });
                if (by_number) {
                    for (const E::PlayerAdvancement& a : p.advancements) {
                        const u32 its = called(a.id);
                        if (!a.by_criteria) all.push_back(cond(cond::kDone, a.done, its));
                        for (const auto& [criterion, met] : a.criteria)
                            all.push_back(cond(cond::kMet, met, its, called(criterion)));
                    }
                    p.advancements.clear();
                }
                const bool nothing_else = p.number[0].any() && p.number[1].any() && p.number[2].any() && p.any_mode &&
                                          !p.has_input && p.stats.empty() && p.recipes.empty() && p.advancements.empty();
                const bool looks_alone = nothing_else && p.other.size() == 1 && p.other[0].parts.size() == 1 &&
                                         p.other[0].parts[0].kind == E::kType && !p.other[0].parts[0].types.empty();
                if (by_number && nothing_else && p.other.empty()) {
                    break;  // (whoever is no player has made none)
                } else if (looks_alone) {
                    const std::vector<u16>& types = p.other[0].parts[0].types;
                    all.push_back(of_set(cond::kLooksAt, {types.begin(), types.end()}));
                } else {
                    keep();
                }
                break;
            }
            case E::kLightning:
                if (p.other.empty())
                    all.push_back(cond(cond::kFires, 0, range(p.number[0])));
                else
                    keep();
                break;
            default: keep(); break;
        }
    }
    if (!rest.parts.empty()) all.push_back(beside(of_entity_filter(std::move(rest))));
    return together(cond::kAll, std::move(all));
}

// ---- a condition of a loot table, asked of somebody (EntityPredicate.createContext: THIS_ENTITY, and ORIGIN, which is where the
// player is) or of a block's place (`of_place`)
u32 Maker::fold(LootCondition&& c, bool of_place) {
    using C = LootCondition;
    switch (c.kind) {
        case C::kAllOf:
        case C::kAnyOf: {
            std::vector<u32> all;
            for (LootCondition& t : c.terms) all.push_back(fold(std::move(t), of_place));
            return together(c.kind == C::kAllOf ? cond::kAll : cond::kAny, std::move(all));
        }
        case C::kInverted: return cond(cond::kNot, 0, fold(std::move(c.terms[0]), of_place));
        case C::kEntityProperties:
            if (of_place || c.target != LootTarget::kThis) break;
            return c.any ? cond(cond::kAll) : fold(std::move(c.entity[0]));
        case C::kMatchBlock: {  // (of BLOCK_STATE: each of these triggers puts the state there that is there as it is called)
            std::vector<u32> states;
            if (!of_place || !states_of(c.block[0], false, states)) break;
            return of_set(cond::kBlockAt, std::move(states), 0, kHere);
        }
        case C::kLocationCheck: {
            if (!of_place) break;
            if (c.any) return cond(cond::kAll);
            LocationFilter& l = c.location[0];
            std::vector<u32> all, states;
            const bool near = std::all_of(std::begin(c.offset), std::end(c.offset), [](i32 v) { return v >= -8 && v < 8; });
            const bool here = std::all_of(std::begin(c.offset), std::end(c.offset), [](i32 v) { return v == 0; });
            if (near && !l.block.empty() && states_of(l.block[0], false, states)) {
                u32 off = 0;
                for (u32 a = 0; a < 3; ++a) off |= static_cast<u32>(c.offset[a] + 8) << 4 * a;
                all.push_back(of_set(cond::kBlockAt, std::move(states), 0, off));
                l.block.clear();
            }
            if (here && !l.any_biome) {
                all.push_back(of_set(cond::kBiomeAt, {l.biomes.begin(), l.biomes.end()}));
                l.any_biome = true;
            }
            if (here && l.smokey >= 0) all.push_back(cond(cond::kSmokeAt, l.smokey != 0)), l.smokey = -1;
            if (!nothing_left(l)) all.push_back(beside(std::move(c)));
            return together(cond::kAll, std::move(all));
        }
        case C::kMatchTool:
            if (!of_place) break;
            if (no_tool_) return cond(cond::kAny);
            return cond(cond::kTool, 0, c.any ? cond(cond::kAll) : fold(std::move(c.item[0])));
        default: break;
    }
    return beside(std::move(c));
}

// ---- of a stack
u32 Maker::fold(ItemFilter&& f) {
    std::vector<u32> all;
    if (!f.any_item) all.push_back(of_set(cond::kItem, {f.items.begin(), f.items.end()}));
    f.any_item = true, f.items.clear();
    for (auto& [component, value] : f.components.exact) {
        std::vector<std::pair<u32, std::vector<u8>>>& values = made_.beside.values;
        const auto [at, is_new] = values_.try_emplace({u32{component}, std::move(value)}, static_cast<u32>(values.size()));
        if (is_new) values.push_back(at->first);
        full_ |= values.size() > kMostRows;
        all.push_back(cond(cond::kIs, 0, at->second));
    }
    f.components.exact.clear();
    std::erase_if(f.components.partial, [&](const ComponentTest& t) {
        if (t.kind == ComponentTest::kJukeboxPlayable && t.any[0]) return all.push_back(cond(cond::kHas, 0, t.type)), true;
        if (t.kind != ComponentTest::kEnchantments || t.type != component::kEnchantments) return false;
        if (!std::all_of(t.enchantments.begin(), t.enchantments.end(),
                         [](const EnchantmentFilter& e) { return !e.any_enchantment && e.enchantments.size() == 1; }))
            return false;
        for (const EnchantmentFilter& e : t.enchantments) {
            Bounds levels = e.levels;
            if (levels.any()) levels.has_min = true, levels.min = 1;  // ("if (level == 0) return false": gen_criteria has it so)
            all.push_back(cond(cond::kEnchanted, 0, e.enchantments[0], range(levels)));
        }
        return true;
    });
    if (!f.count.any() || !f.components.empty()) {
        std::vector<ItemFilter>& items = made_.beside.items;
        items.push_back(std::move(f));
        full_ |= items.size() > kMostRows;
        all.push_back(cond(cond::kBeside, 0, static_cast<u32>(items.size() - 1)));
    }
    return together(cond::kAll, std::move(all));
}

// ---- of a hit
void Maker::fold(DamageFilter&& f, std::vector<u32>& out) {
    for (const DamageFilter::Tagged& t : f.tags) {
        const u32 set = set_of({t.types.begin(), t.types.end()});
        if (set != kNever)
            out.push_back(cond(cond::kDamageType, t.expected, set));
        else if (t.expected)
            out.push_back(cond(cond::kAny));
    }
    if (!f.direct.empty()) out.push_back(cond(cond::kDirect, 0, fold(std::move(f.direct[0]))));
    if (!f.source.empty()) out.push_back(cond(cond::kCause, 0, fold(std::move(f.source[0]))));
    if (f.is_direct >= 0) out.push_back(cond(cond::kIsDirect, f.is_direct != 0));
}

// ---------------------------------------------------------------------------- a trigger's fields

bool Maker::entity(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return true;
    LootCondition c;
    if (!read_condition(*r_, tag, c)) return r_->no(std::string(key) + ": " + r_->why);
    add(out, field, fold(std::move(c), false));
    return true;
}
// A list, of no more than are read here.
bool Maker::list(nbt::Tag in, std::string_view key, nbt::Tag& out) {
    out = in.get(key);
    if (!out) return true;
    if (!out.collection()) return r_->no("Not a list: " + std::string(key));
    return out.size() <= kMostParts || r_->no(std::string(key) + " asks for more than " + std::to_string(kMostParts));
}
bool Maker::entities(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out) {
    nbt::Tag all;
    if (!list(in, key, all)) return false;
    if (!all) return true;
    for (const nbt::Tag t : all.elements()) {
        LootCondition c;
        if (!read_condition(*r_, t, c)) return r_->no(std::string(key) + ": " + r_->why);
        add(out, field, fold(std::move(c), false));
    }
    return true;
}
bool Maker::item(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return true;
    ItemFilter f;
    if (!read_item_filter(*r_, tag, f)) return r_->no(std::string(key) + ": " + r_->why);
    add(out, field, fold(std::move(f)));
    return true;
}
bool Maker::items(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out) {
    nbt::Tag all;
    if (!list(in, key, all)) return false;
    if (!all) return true;
    for (const nbt::Tag t : all.elements()) {
        ItemFilter f;
        if (!read_item_filter(*r_, t, f)) return r_->no(std::string(key) + ": " + r_->why);
        add(out, field, fold(std::move(f)));
    }
    return true;
}
bool Maker::number(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out, bool whole, bool square) {
    Bounds b;
    if (!read_bounds(*r_, in, key, whole, b)) return false;
    if (!b.any()) add(out, field, cond(cond::kNumber, 0, range(b, square)));
    return true;
}

// `blocks` and `state`, each by itself: EnterBlockTrigger, SlideDownBlockTrigger, BeeNestDestroyedTrigger.
bool Maker::state(nbt::Tag in, std::vector<Term>& out) {
    if (!in.get("blocks") && !in.get("state")) return true;
    BlockFilter f;
    if (!read_block_filter(*r_, in, f)) return false;
    f.has_nbt = false, f.components = {};  // (fields of these names are none of the trigger's)
    std::vector<u32> states;
    states_of(f, true, states);
    add(out, field::kState, of_set(cond::kState, std::move(states)));
    return true;
}

// DamagePredicate: {dealt, taken, source_entity, blocked, type}
bool Maker::damage(nbt::Tag in, std::vector<Term>& out) {
    const nbt::Tag tag = in.get("damage");
    if (!tag) return true;
    if (tag.type != nbt::kCompound) return r_->no("Not a predicate of damage");
    Bounds dealt, taken;
    i8 blocked = -1;
    if (!read_bounds(*r_, tag, "dealt", false, dealt) || !read_bounds(*r_, tag, "taken", false, taken) ||
        !read_flag(*r_, tag, "blocked", blocked))
        return false;
    std::vector<u32> all;
    if (const nbt::Tag type = tag.get("type")) {
        DamageFilter f;
        if (!read_damage_filter(*r_, type, f)) return false;
        std::vector<u32> source;
        fold(std::move(f), source);
        if (!source.empty()) all.push_back(together(cond::kAll, std::move(source)));
    }
    if (blocked >= 0) all.push_back(cond(cond::kBlocked, blocked != 0));
    if (!dealt.any()) all.push_back(cond(cond::kDealt, 0, range(dealt)));
    if (!taken.any()) all.push_back(cond(cond::kTaken, 0, range(taken)));
    if (const nbt::Tag source = tag.get("source_entity")) {
        EntityFilter f;
        if (!read_entity_filter(*r_, source, f)) return false;
        all.push_back(cond(cond::kCause, 0, fold(std::move(f))));
    }
    if (!all.empty()) add(out, field::kDamage, together(cond::kAll, std::move(all)));
    return true;
}
// KilledTrigger: `killing_blow`, a DamageSourcePredicate
bool Maker::blow(nbt::Tag in, std::vector<Term>& out) {
    const nbt::Tag tag = in.get("killing_blow");
    if (!tag) return true;
    DamageFilter f;
    if (!read_damage_filter(*r_, tag, f)) return false;
    std::vector<u32> all;
    fold(std::move(f), all);
    if (!all.empty()) add(out, field::kBlow, together(cond::kAll, std::move(all)));
    return true;
}

bool Maker::place(nbt::Tag in, std::vector<Term>& out) {
    const nbt::Tag tag = in.get("location");
    if (!tag) return true;
    LootCondition c;
    if (!read_condition(*r_, tag, c)) return r_->no("location: " + r_->why);
    add(out, field::kPlace, fold(std::move(c), true));
    return true;
}

// DistancePredicate, from where it began (`start_position`: a LocationPredicate of there) to where the player is.
bool Maker::way(nbt::Tag in, bool starts, std::vector<Term>& out) {
    if (const nbt::Tag tag = starts ? in.get("start_position") : nbt::Tag{}) {
        LocationFilter l;
        if (!read_location_filter(*r_, tag, l)) return false;
        if (!l.position[1].any()) add(out, field::kStart, cond(cond::kHeight, 0, range(l.position[1])));
        l.position[1] = {};
        if (!nothing_left(l)) {
            made_.beside.places.push_back(std::move(l));
            full_ |= made_.beside.places.size() > kMostRows;
            add(out, field::kStart, cond(cond::kBeside, 0, static_cast<u32>(made_.beside.places.size() - 1)));
        }
    }
    const nbt::Tag tag = in.get("distance");
    if (!tag) return true;
    DistanceFilter d;
    if (!read_distance_filter(*r_, tag, d)) return false;
    for (const auto& [bounds, axis] :
         {std::pair(&d.y, 0u), {&d.horizontal, kAcross}, {&d.absolute, kInAll}, {&d.x, kAlongX}, {&d.z, kAlongZ}})
        if (!bounds->any()) add(out, field::kDistance, cond(cond::kFar, axis, range(*bounds, axis == kAcross || axis == kInAll)));
    return true;
}

bool Maker::effects(nbt::Tag in, std::vector<Term>& out) {
    const nbt::Tag tag = in.get("effects");
    if (!tag) return true;
    EffectsFilter f;
    if (!read_effects_filter(*r_, tag, f)) return false;
    const bool there_alone = std::all_of(f.each.begin(), f.each.end(), [](const EffectsFilter::Each& e) {
        return e.amplifier.any() && e.duration.any() && e.ambient < 0 && e.visible < 0 && e.effect < 64;
    });
    if (there_alone) {
        std::vector<u32> ids;
        for (const EffectsFilter::Each& e : f.each) ids.push_back(e.effect);
        const u32 n = static_cast<u32>(ids.size());
        if (n) add(out, field::kEffects, of_set(cond::kEffects, std::move(ids), n));
        return true;
    }
    made_.beside.effects.push_back(std::move(f));
    full_ |= made_.beside.effects.size() > kMostRows;
    add(out, field::kEffects, cond(cond::kBeside, 0, static_cast<u32>(made_.beside.effects.size() - 1)));
    return true;
}
bool Maker::potion(nbt::Tag in, std::vector<Term>& out) {
    const nbt::Tag tag = in.get("potion");
    if (!tag) return true;
    ComponentTest t;
    if (!component_test_named("minecraft:potion_contents", t) || !read_component_test(*r_, tag, t)) return false;
    made_.beside.potions.push_back(std::move(t));
    full_ |= made_.beside.potions.size() > kMostRows;
    add(out, field::kPotion, cond(cond::kBeside, 0, static_cast<u32>(made_.beside.potions.size() - 1)));
    return true;
}

// ResourceKey.codec(Registries.DIMENSION): any name is one.
bool Maker::dimension(nbt::Tag in, std::string_view key, u8 field, std::vector<Term>& out) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return true;
    const std::string name = loot_name(tag);
    if (name.empty()) return r_->no("Not the name of a dimension: " + std::string(key));
    const u32 d = dimension_named(name);
    add(out, field, d == kNoDimension ? cond(cond::kAny) : cond(cond::kDimension, d));
    return true;
}

// Recipe.LIST_CODEC: a holder set, each by its name - or written out: such a one is no recipe that anything is ever made by.
bool Maker::recipes(nbt::Tag in, Asked& out) {
    const nbt::Tag tag = in.get("recipes");
    if (!tag) return r_->missing("recipes");
    std::vector<u32> any;
    const bool good = each_of_set(*r_, tag, recipe_tags_, "minecraft:recipe", [&](nbt::Tag t) {
        if (t.type == nbt::kCompound) return true;
        std::string id = loot_name(t);
        if (id.empty()) return r_->no("Not a recipe");
        if (recipe_ && !recipe_(ctx_, id)) return r_->no("Unknown recipe '" + id + "'");
        if (out.recipes.size() >= kMostParts) return r_->no("recipes names more than " + std::to_string(kMostParts));
        may_.step(1 + out.recipes.size() / 8);
        if (std::find(out.recipes.begin(), out.recipes.end(), id) != out.recipes.end()) return true;
        any.push_back(named(id));
        out.recipes.push_back(std::move(id));
        return true;
    });
    if (good) add(out.terms, field::kRecipe, together(cond::kAny, std::move(any)));
    return good;
}
// LootTable.LIST_CODEC, likewise.
bool Maker::tables(nbt::Tag in, std::vector<Term>& out) {
    const nbt::Tag tag = in.get("loot_tables");
    if (!tag) return r_->missing("loot_tables");
    std::vector<u32> any;
    const bool good = each_of_set(*r_, tag, LootRegistry::kTable, [&](nbt::Tag t) {
        if (t.type == nbt::kCompound) return true;
        const std::string id = loot_name(t);
        if (id.empty()) return r_->no("Not a loot table");
        if (known_ && !loot_name_there(known_, LootRegistry::kTable, id)) return r_->no("Unknown loot table '" + id + "'");
        if (any.size() >= kMostParts) return r_->no("loot_tables names more than " + std::to_string(kMostParts));
        any.push_back(named(id));
        tables_.insert(id);
        return true;
    });
    if (good) add(out, field::kTable, together(cond::kAny, std::move(any)));
    return good;
}

// The codec of each trigger's TriggerInstance. `player` is every one's but `impossible`'s, which reads nothing.
bool Maker::fields(nbt::Tag in, std::string_view trigger, Asked& out) {
    std::vector<Term>& t = out.terms;
    namespace f = field;
    const auto is = [&](std::initializer_list<std::string_view> names) {
        return std::find(names.begin(), names.end(), trigger) != names.end();
    };
    const auto its_own = [&]() -> bool {
        if (is({"player_killed_entity", "entity_killed_player", "kill_mob_near_sculk_catalyst"}))
            return entity(in, "entity", f::kEntity, t) && blow(in, t);
        if (is({"enter_block", "slide_down_block"})) return state(in, t);
        if (trigger == "inventory_changed") {
            const nbt::Tag slots = in.get("slots");
            if (slots && slots.type != nbt::kCompound) return r_->no("Not a predicate of slots");
            return items(in, "items", f::kHeld, t) &&
                   (!slots || (number(slots, "occupied", f::kOccupied, t) && number(slots, "full", f::kFull, t) &&
                               number(slots, "empty", f::kEmpty, t)));
        }
        if (trigger == "recipe_unlocked") return recipes(in, out);
        if (trigger == "player_hurt_entity") return damage(in, t) && entity(in, "entity", f::kEntity, t);
        if (trigger == "entity_hurt_player") return damage(in, t);
        if (trigger == "enchanted_item") return item(in, "item", f::kItem, t) && number(in, "levels", f::kLevels, t);
        if (is({"filled_bucket", "consume_item", "used_totem", "shot_crossbow", "using_item"}))
            return item(in, "item", f::kItem, t);
        if (trigger == "brewed_potion") return potion(in, t);
        if (trigger == "construct_beacon") return number(in, "level", f::kNumber, t);
        if (trigger == "used_ender_eye") return number(in, "distance", f::kAway, t, false, true);
        if (is({"summoned_entity", "tame_animal"})) return entity(in, "entity", f::kEntity, t);
        if (trigger == "bred_animals")
            return entity(in, "parent", f::kParent, t) && entity(in, "partner", f::kPartner, t) &&
                   entity(in, "child", f::kChild, t);
        if (is({"location", "slept_in_bed", "tick", "hero_of_the_village", "voluntary_exile", "started_riding",
                "avoid_vibration"}))
            return true;
        if (trigger == "cured_zombie_villager")
            return entity(in, "zombie", f::kEntity, t) && entity(in, "villager", f::kVillager, t);
        if (trigger == "villager_trade") return entity(in, "villager", f::kVillager, t) && item(in, "item", f::kItem, t);
        if (trigger == "item_durability_changed")
            return item(in, "item", f::kItem, t) && number(in, "durability", f::kDurability, t) &&
                   number(in, "delta", f::kDelta, t);
        if (trigger == "levitation") return way(in, false, t) && number(in, "duration", f::kDuration, t);
        if (trigger == "changed_dimension") return dimension(in, "from", f::kFrom, t) && dimension(in, "to", f::kTo, t);
        if (is({"placed_block", "item_used_on_block", "allay_drop_item_on_block", "default_block_use", "any_block_use"})) {
            no_tool_ = trigger == "default_block_use";  // (LootContextParamSets.BLOCK_USE has none)
            return place(in, t);
        }
        if (trigger == "effects_changed") return effects(in, t) && entity(in, "source", f::kSource, t);
        if (is({"nether_travel", "fall_from_height", "ride_entity_in_lava"})) return way(in, true, t);
        if (trigger == "fall_after_explosion") return way(in, true, t) && entity(in, "cause", f::kCause, t);
        if (trigger == "fishing_rod_hooked")
            return item(in, "rod", f::kRod, t) && entity(in, "entity", f::kHooked, t) && item(in, "item", f::kItem, t);
        if (trigger == "channeled_lightning") return entities(in, "victims", f::kVictim, t);
        if (trigger == "spear_mobs") {  // ExtraCodecs.POSITIVE_INT; "requiredCount < this.count.get()" is what says no
            const nbt::Tag count = in.get("count");
            if (!count) return true;
            if (!count.numeric() || count.as_int() <= 0) return r_->no("Value must be positive: count");
            Bounds least;
            least.has_min = true, least.min = count.as_int();
            add(t, f::kNumber, cond(cond::kNumber, 0, range(least)));
            return true;
        }
        if (trigger == "killed_by_arrow")
            return entities(in, "victims", f::kVictim, t) && number(in, "unique_entity_types", f::kNumber, t) &&
                   item(in, "fired_from_weapon", f::kWeapon, t);
        if (trigger == "bee_nest_destroyed")
            return state(in, t) && item(in, "item", f::kItem, t) && number(in, "num_bees_inside", f::kNumber, t);
        if (trigger == "target_hit")
            return number(in, "signal_strength", f::kNumber, t) && entity(in, "projectile", f::kEntity, t);
        if (trigger == "player_generates_container_loot") return tables(in, t);
        if (is({"thrown_item_picked_up_by_entity", "thrown_item_picked_up_by_player", "player_interacted_with_entity",
                "player_sheared_equipment"}))
            return item(in, "item", f::kItem, t) && entity(in, "entity", f::kEntity, t);
        if (trigger == "lightning_strike")
            return entity(in, "lightning", f::kLightning, t) && entity(in, "bystander", f::kEntity, t);
        if (is({"recipe_crafted", "crafter_recipe_crafted"}))
            return recipes(in, out) && items(in, "ingredients", f::kIngredient, t);
        return r_->not_yet("The trigger '" + std::string(trigger) + "'");
    };
    if (trigger == "impossible") return true;
    return entity(in, "player", f::kPlayer, t) && its_own();
}

bool Maker::read(nbt::Tag criterion, Asked& out, Lacks& lacks, std::string& why) {
    LootReading r{known_, why};
    r_ = &r;
    if (criterion.type != nbt::kCompound) return r.no("Not a criterion");
    if (!criterion.get("trigger")) return r.missing("trigger");
    const std::string name = loot_name(criterion.get("trigger"));
    const std::string_view plain = plain_loot_name(name);
    const auto* const at = std::find(std::begin(trigger::kNames), std::end(trigger::kNames), plain);
    if (plain.empty() || at == std::end(trigger::kNames)) return r.no("Unknown trigger '" + name + "'");
    out.trigger = static_cast<u8>(at - trigger::kNames);
    static constexpr u8 kNothing[] = {nbt::kCompound, 0};  // (what a trigger reads where `conditions` is left out)
    if (!nothing_.root() && nothing_.parse(kNothing, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
    const nbt::Tag conditions = criterion.get("conditions");
    if (conditions && conditions.type != nbt::kCompound) return r.no("Not a map: conditions");
    if (!fields(conditions ? conditions : nothing_.root(), plain, out)) {
        lacks = {std::move(r.unknown), r.not_here};
        return false;
    }
    if (full_) return r.no("What all advancements ask is more than this server has room for");
    std::stable_sort(out.terms.begin(), out.terms.end(), [&](const Term& a, const Term& b) {
        return std::pair(cost(a.cond), a.field == field::kPlayer) < std::pair(cost(b.cond), b.field == field::kPlayer);
    });
    return true;
}

// ---------------------------------------------------------------------------- all of them

namespace {

// Lists by number as one array, and where each begins in it.
void flat(const std::vector<std::vector<u16>>& lists, std::vector<u32>& first, std::vector<u16>& all) {
    first.reserve(lists.size() + 1);
    for (const std::vector<u16>& of : lists) {
        first.push_back(static_cast<u32>(all.size()));
        all.insert(all.end(), of.begin(), of.end());
    }
    first.push_back(static_cast<u32>(all.size()));
}

}  // namespace

bool Maker::finish(std::vector<Asked>&& all, std::span<const u32> hashes, std::span<const u16> ranks, Made& out, std::string& why,
                   const Number& number) {
    namespace f = field;
    const auto no = [&](std::string what) {
        why = std::move(what);
        return false;
    };
    // How much one event of a trigger may have asked at the most: half a dozen milliseconds, if every criterion of it listens and
    // none says no before its last word. (What is beside the rows pays for itself: LootWork.)
    constexpr u64 kMostAsked = 1u << 20;
    constexpr u64 kSlots = 43;  // of an inventory
    std::vector<std::vector<u16>> by_trigger(trigger::kCount), by_item(world::item_count()),
        by_biome(proto::reg::worldgen_biome::count());
    std::map<std::string, std::vector<u16>> by_recipe;
    std::vector<std::vector<u16>> by_advanced(trigger::kCount);
    std::vector<u32> entered;
    // PlayerPredicate.matches: "if (advancement == null || !...test(...)) return false", and of a criterion that there is not as
    // well: whichever way round it is asked. (A row that is another's now is nobody else's: they are all made by now.)
    for (table::Cond& c : made_.conds) {
        if (c.kind != cond::kDone && c.kind != cond::kMet) continue;
        const u32 its = !number ? kNobody : number(made_.called[c.a], c.kind == cond::kMet ? &made_.called[c.b] : nullptr);
        if (its != kNobody) {
            const u32 whose = c.kind == cond::kMet ? number(made_.called[c.a], nullptr) : its;
            if (whose / 64 >= made_.asked_about.size()) made_.asked_about.resize(whose / 64 + 1);
            made_.asked_about[whose / 64] |= u64{1} << whose % 64;
        }
        c = its == kNobody ? table::Cond{cond::kAny, 0, 0, 0} : table::Cond{c.kind, c.n, static_cast<u16>(its), 0};
    }
    std::array<std::vector<u16>, trigger::kCount> of;
    std::array<u64, trigger::kCount> asked{};
    u64 listed = 0;

    const auto members = [&](u32 which, auto&& fn) {
        const table::Set& s = made_.sets[made_.conds[which].a];
        for (u32 i = 0; i < s.n; ++i)
            for (u32 id = made_.spans[s.first + i].lo; id <= made_.spans[s.first + i].hi; ++id) fn(id);
    };
    // Of what is asked of one stack, that which says of which items it may be; kNever: it is of any.
    const auto item_of = [&](u32 which) {
        const table::Cond c = made_.conds[which];
        if (c.kind == cond::kItem) return which;
        if (c.kind == cond::kAll)
            for (u32 i = 0; i < c.n; ++i)
                if (made_.conds[made_.refs[c.a + i]].kind == cond::kItem) return u32{made_.refs[c.a + i]};
        return kNever;
    };
    const auto words = [&](const auto& self, u32 which) -> u64 {  // how many conditions it is
        const table::Cond c = made_.conds[which];
        u64 n = 1;
        switch (c.kind) {
            case cond::kAll:
            case cond::kAny:
                for (u32 i = 0; i < c.n; ++i) n += self(self, made_.refs[c.a + i]);
                return n;
            case cond::kNot:
            case cond::kDirect:
            case cond::kCause:
            case cond::kWears:
            case cond::kVehicle:
            case cond::kPassenger:
            case cond::kTool: return n + self(self, c.a);
            default: return n;
        }
    };

    // Whether it asks for nothing but which advancements somebody has made: of something, or it is so with every event.
    const auto advanced = [&](const auto& self, u32 which) -> bool {
        const table::Cond c = made_.conds[which];
        if (c.kind == cond::kNot) return self(self, c.a);
        if (c.kind != cond::kAll && c.kind != cond::kAny) return c.kind == cond::kDone || c.kind == cond::kMet;
        for (u32 i = 0; i < c.n; ++i)
            if (!self(self, made_.refs[c.a + i])) return false;
        return true;
    };

    for (usize i = 0; i < all.size(); ++i) {
        const u16 c = static_cast<u16>(i);
        std::vector<Term>& terms = all[i].terms;
        const u32 trigger = all[i].trigger;
        of[trigger].push_back(c);
        table::Criterion row{static_cast<u32>(made_.terms.size()), 0, static_cast<u16>(terms.size()), static_cast<u8>(trigger),
                             0};
        const bool alone = terms.size() == 1;
        u64 works = 1;
        for (const Term& t : terms) works += words(words, t.cond) * (t.field == f::kHeld ? kSlots : 1);
        const auto walked = [&] { by_trigger[trigger].push_back(c), asked[trigger] += works; };
        const auto held = std::count_if(terms.begin(), terms.end(), [](const Term& t) { return t.field == f::kHeld; });
        if (trigger == trigger::kInventoryChanged && held == 1) {
            // "if (items.size() == 1) return !changedItem.isEmpty() && items.get(0).test(changedItem)": of the one that changed
            Term& it = *std::find_if(terms.begin(), terms.end(), [](const Term& t) { return t.field == f::kHeld; });
            it.field = f::kItem;
            const u32 item = item_of(it.cond);
            row.asks = !(alone && item == it.cond);
            if (item == kNever) {
                made_.of_any_item.push_back(c), asked[trigger] += works;
            } else {
                members(item, [&](u32 id) {
                    if (id == 0 || id >= by_item.size()) return;  // (air is no item's that changed)
                    by_item[id].push_back(c), ++listed;
                });
                if (row.asks) asked[trigger] += works;
            }
        } else if (trigger == trigger::kLocation && alone && terms[0].field == f::kPlayer &&
                   made_.conds[terms[0].cond].kind == cond::kBiome) {
            members(terms[0].cond, [&](u32 id) {
                if (id < by_biome.size()) by_biome[id].push_back(c), ++listed;
            });
        } else if (trigger == trigger::kRecipeUnlocked) {
            row.asks = !alone;
            for (std::string& id : all[i].recipes) by_recipe[std::move(id)].push_back(c), ++listed;
            if (row.asks) asked[trigger] += works;
        } else if (trigger != trigger::kImpossible && !terms.empty() &&
                   std::all_of(terms.begin(), terms.end(),
                               [&](const Term& t) { return t.field == f::kPlayer && advanced(advanced, t.cond); })) {
            by_advanced[trigger].push_back(c), asked[trigger] += works;
        } else if (trigger != trigger::kImpossible) {
            walked();
        }
        if (trigger == trigger::kEnterBlock) {
            const auto* const state =
                std::find_if(terms.data(), terms.data() + terms.size(), [](const Term& t) { return t.field == f::kState; });
            if (state == terms.data() + terms.size())
                entered.push_back(proto::gen::block::kStateCount);  // (whatever the block is)
            else if (made_.conds[state->cond].kind == cond::kState)
                members(state->cond, [&](u32 id) { entered.push_back(id); });
        }
        made_.terms.insert(made_.terms.end(), terms.begin(), terms.end());
        made_.criteria.push_back(row);
        constexpr u64 kMostListed = 4'000'000;  // (u16 each, and as many looks at most)
        if (listed > kMostListed || !may_.step(works)) return no("The advancements ask for too many items");
    }
    for (u32 t = 0; t < trigger::kCount; ++t)
        if (asked[t] > kMostAsked)
            return no("What the advancements ask of minecraft:" + std::string(trigger::kNames[t]) +
                      " together is more than this server asks of one event");

    if (std::find(entered.begin(), entered.end(), proto::gen::block::kStateCount) != entered.end()) {
        entered.resize(proto::gen::block::kStateCount);
        for (u32 s = 0; s < entered.size(); ++s) entered[s] = s;
    }
    u32 entered_set = set_of(std::move(entered));
    if (entered_set == kNever) {  // (a set of nothing: whose one span is behind all there is)
        entered_set = static_cast<u32>(made_.sets.size());
        made_.sets.push_back({static_cast<u16>(made_.spans.size()), 0});
    }
    if (full_ || made_.sets.size() > kMostRows) return no("What all advancements ask is more than this server has room for");

    // gen_criteria.vanilla_order: a HashMap of PlayerAdvancements$TriggerInstanceKey, as large as it had to become for them.
    for (std::vector<u16>& mine : of) {
        usize slots = 16;
        while (mine.size() > slots * 3 / 4) slots *= 2;
        const auto bucket = [&](u16 c) { return (hashes[c] ^ hashes[c] >> 16) & (slots - 1); };
        std::stable_sort(mine.begin(), mine.end(),
                         [&](u16 a, u16 b) { return std::tuple(bucket(a), ranks[a]) < std::tuple(bucket(b), ranks[b]); });
        for (usize i = 0; i < mine.size(); ++i) made_.criteria[mine[i]].order = static_cast<u16>(i);
    }

    flat(by_trigger, made_.trigger_first, made_.of_trigger);
    flat(by_item, made_.item_first, made_.of_item);
    flat(by_biome, made_.biome_first, made_.of_biome);
    flat(by_advanced, made_.advanced_first, made_.of_advanced);
    out = std::move(made_);
    // (`called` and the names of recipes lie still from here on: what looks at them is made last.)
    out.names.assign(out.called.begin(), out.called.end());
    for (const auto& [id, mine] : by_recipe) {
        out.recipes.push_back(out.called[names_.find(id)->second]);
        out.recipe_first.push_back(static_cast<u32>(out.of_named_recipe.size()));
        out.of_named_recipe.insert(out.of_named_recipe.end(), mine.begin(), mine.end());
    }
    out.recipe_first.push_back(static_cast<u32>(out.of_named_recipe.size()));

    Rows& r = out.rows;
    r.conds = out.conds.data(), r.refs = out.refs.data(), r.sets = out.sets.data(), r.spans = out.spans.data();
    r.ranges = out.ranges.data(), r.names = out.names.data(), r.terms = out.terms.data(), r.criteria = out.criteria.data();
    r.trigger_first = out.trigger_first.data(), r.of_trigger = out.of_trigger.data();
    r.item_first = out.item_first.data(), r.of_item = out.of_item.data();
    r.biome_first = out.biome_first, r.of_biome = out.of_biome.data();
    r.of_any_item = out.of_any_item;
    if (!out.of_advanced.empty()) out.asked_about.resize(0x10000 / 64), r.asked_about = out.asked_about.data();
    if (!out.of_advanced.empty()) r.advanced_first = out.advanced_first.data(), r.of_advanced = out.of_advanced.data();
    r.recipes = out.recipes, r.recipe_first = out.recipe_first.data(), r.of_named_recipe = out.of_named_recipe.data();
    r.entered = entered_set;
    r.beside = &out.beside;
    return true;
}

}  // namespace server::criteria
