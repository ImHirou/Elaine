// SPDX-License-Identifier: GPL-3.0-or-later
// What a block drops: its loot table, run for the tool that broke it. From the 26.3 jar:
//   BlockBehaviour.getDrops, LootTable.getRandomItems / createStackSplitter, LootPool.addRandomItems,
//   LootPoolEntryContainer.expand, AlternativesEntry, LootItemConditionalFunction and the
//   conditions, functions and number providers the tables of blocks use (MatchBlock, MatchTool,
//   BonusLevelTableCondition, LootItemRandomChanceCondition, LocationCheck, ExplosionCondition,
//   SetItemCountFunction, ApplyBonusCount, LimitCount, CopyComponentsFunction),
//   Block.dropResources / popResource, InfestedBlock.spawnAfterBreak
//
// The tables are the jar's, as rows (gen::loot, tools/mcgen/gen_mining.py); a row's kind is a case
// here, written from its class. A table of a block is pools of one roll over one entry, so nothing
// is drawn by weight: a pool's condition, then the first of the entry's alternatives that holds
// makes a stack, and the functions of the entry, the pool and the table shape it, in that order.
// Draws are made where vanilla makes them - a condition that is not reached draws nothing.
//
// What a table asks of the world besides the block: the tool (ItemStack.EMPTY where nobody held
// one), whether an entity broke the block, the block above or below (the other half of a plant),
// the block entity's name - and how large the explosion was that took the block, where its drops decay
// (EXPLOSION_RADIUS: the game rules *_explosion_drop_decay).
//
// The tables of containers (LootContextParamSets.CHEST) are run by the same rows: pools of
// several rolls over entries drawn by weight, and functions that shape a whole stack -
//   LootTable.fill / shuffleAndSplitItems / getAvailableSlots, Util.shuffle,
//   SetItemDamageFunction, EnchantRandomlyFunction, EnchantWithLevelsFunction and
//   EnchantmentHelper.selectEnchantment / getAvailableEnchantmentResults / filterCompatibleEnchantments,
//   SetEnchantmentsFunction, SetStewEffectFunction, SetInstrumentFunction, SetNameFunction,
//   FilteredFunction, DiscardItem, ExplorationMapFunction; LocationCheck of a biome.
// What is fished (LootContextParamSets.FISHING) is the one table that asks for luck: its entries have a quality, by which that
// makes more or less of what each weighs (UniformContainerBase.EntryBase.getWeight), and what weighs nothing is not among those
// that are drawn (LootPool.addRandomItem). A pool's bonus rolls are nought in every table of the jar.
// A stack two enchantments are put on holds them in the order of a map by the JVM's identities
// (ItemEnchantments): which is first is nobody's to say, and here it is the smaller id.
#include "server/items/loot.hpp"
#include "server/entities/enchantment_effects.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "base/few.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/patched.hpp"
#include "item/recipes.hpp"
#include "item/tool.hpp"
#include "server/game.hpp"
#include "server/items/loot_level.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
using item::ItemStack;
using world::BlockState;
namespace rows = gen::loot;
namespace tag = gen::tag;
namespace block_kind = gen::block_kind;

namespace loot {

namespace {

// ItemStack.getCount: of a stack that is empty - no count, or less - none.
ALWAYS_INLINE i32 count_of(const Drop& d) { return d.count > 0 ? d.count : 0; }

// Math.round(float): the nearest int, a half upwards - exactly, which a float's "x + 0.5f" is not.
// (What no int holds is the nearest that does: a cost that a command wrote.)
i32 java_round(float x) {
    const double r = std::floor(static_cast<double>(x) + 0.5);
    return r >= 2147483647.0 ? INT32_MAX : r <= -2147483648.0 ? INT32_MIN : static_cast<i32>(r);
}

// The stack with component `type` set to `value` (PatchedDataComponentMap.set: what the item has
// anyway is not said again).
void set_component(ItemStack& s, u32 type, std::span<const u8> value) {
    item::PatchBuilder patch(s.patch());
    patch.set(type, value);
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) s = ItemStack(s.item(), s.count(), item::sanitized(s.item(), id));
}
void set_varint(ItemStack& s, u32 type, u32 v) {
    u8 value[16];  // (put_varint stores eight bytes, whatever the number's length)
    set_component(s, type, {value, static_cast<usize>(put_varint(value, v) - value)});
}

// ItemEnchantments, as a component's value holds it: (enchantment, level) by enchantment - every one there is, at the most.
struct Enchantments {
    const u32 most = proto::reg::enchantment::count();
    base::Few<u16, 64> id{most};
    base::Few<u8, 64> level{most};
    u32 n = 0;

    explicit Enchantments(std::span<const u8> value) {
        const u8* p = value.data();
        const u8* const end = p + value.size();
        u32 count = 0;
        p += get_varint_slow(p, end, count);
        for (u32 i = 0; i < count && n < most; ++i) {
            u32 e = 0, lv = 0;
            p += get_varint_slow(p, end, e);
            p += get_varint_slow(p, end, lv);
            id[n] = static_cast<u16>(e), level[n++] = static_cast<u8>(lv);
        }
    }
    u32 get(u32 e) const {
        for (u32 i = 0; i < n; ++i)
            if (id[i] == e) return level[i];
        return 0;
    }
    // ItemEnchantments.Mutable.set: a level of nought or less takes the enchantment away.
    void set(u32 e, i32 lv) {
        u32 at = 0;
        while (at < n && id[at] < e) ++at;
        const bool there = at < n && id[at] == e;
        if (lv <= 0) {
            if (!there) return;
            std::copy(&id[at] + 1, &id[0] + n, &id[at]), std::copy(&level[at] + 1, &level[0] + n, &level[at]);
            --n;
            return;
        }
        if (!there) {
            if (n == most) return;
            std::copy_backward(&id[0] + at, &id[0] + n, &id[0] + n + 1);
            std::copy_backward(&level[0] + at, &level[0] + n, &level[0] + n + 1);
            ++n;
            id[at] = static_cast<u16>(e);
        }
        level[at] = static_cast<u8>(std::min(lv, 255));
    }
};

// EnchantmentHelper.updateEnchantments: the stack's ENCHANTMENTS - an enchanted book's
// STORED_ENCHANTMENTS (getComponentType) - through `change`; a stack without the component stays
// as it is.
template <typename Change>
void update_enchantments(ItemStack& s, Change&& change) {
    const u32 type =
        s.item() == gen::item::kEnchantedBook ? item::component::kStoredEnchantments : item::component::kEnchantments;
    const item::Patches::Found found = item::effective(s, type);
    if (found.state != item::Patches::State::kSet) return;
    Enchantments all(found.value);
    change(all);
    base::Few<u8, 64 * 5 + 24> value(usize{all.n} * 5 +
                                     24);  // (a number of three bytes, a level of two; put_varint stores eight)
    u8* p = put_varint(value.data(), all.n);
    for (u32 i = 0; i < all.n; ++i) p = put_varint(put_varint(p, all.id[i]), all.level[i]);
    set_component(s, type, {value.data(), static_cast<usize>(p - value.data())});
}
// ItemStack.enchant: ItemEnchantments.Mutable.upgrade - the higher of the level it has and this one.
void enchant(ItemStack& s, u32 enchantment, i32 level) {
    if (level <= 0) return;
    update_enchantments(s, [&](Enchantments& all) {
        all.set(enchantment, std::max(static_cast<i32>(all.get(enchantment)), std::min(level, 255)));
    });
}

bool in_set(u32 set, u32 what) {  // (of items)
    if (LIKELY(set & rows::kTagSet)) return tag::has(tag::Item{static_cast<u16>(set & ~u32{rows::kTagSet})}, what);
    const rows::ItemSet& of = rows::kItemSets[set];
    const u16* first = rows::kSetItems.data() + of.first;
    return std::binary_search(first, first + of.n, static_cast<u16>(what));
}
// Enchantment.areCompatible
bool compatible(u32 a, u32 b) {
    if (a == b) return false;
    const u16 xa = rows::kEnchantments[a].exclusive, xb = rows::kEnchantments[b].exclusive;
    const auto bars = [](u32 set, u32 other) {
        if (set == rows::kNone) return false;
        if (LIKELY(set & rows::kTagSet)) return tag::has(tag::Enchantment{static_cast<u16>(set & ~u32{rows::kTagSet})}, other);
        return in_set(set, other);
    };
    return !bars(xa, b) && !bars(xb, a);
}

}  // namespace

// EnchantmentHelper.selectEnchantment: the enchantments an item whose ENCHANTABLE is worth `value` gets for so many
// levels, out of `options` in their order.
u32 select_enchantments(const Draws& r, u32 item, u32 value, i32 cost, u32 list, Chosen* results) {
    const rows::List& options = rows::kLists[list];
    return select_enchantments(r, item, value, cost, {rows::kRefs + options.first, options.n}, results);
}
u32 select_enchantments(const Draws& r, u32 item, u32 value, i32 cost, std::span<const u16> options, Chosen* results) {
    if (value == 0) return 0;  // no ENCHANTABLE: nothing, and no draw
    const i32 first = r.next_int(r.user, static_cast<i32>(value / 4 + 1));
    const i32 second = r.next_int(r.user, static_cast<i32>(value / 4 + 1));
    cost = static_cast<i32>(static_cast<u32>(cost) + static_cast<u32>((1 + first) + second));  // (as Java's int: it wraps)
    const float a = r.next_float(r.user);
    const float b = r.next_float(r.user);
    const float span = ((a + b) - 1.0f) * 0.15f;
    cost = std::clamp(java_round(static_cast<float>(cost) + static_cast<float>(cost) * span), 1, INT32_MAX);
    // getAvailableEnchantmentResults: of each that is for the item (isPrimaryItem) - any, for a
    // book - the highest level this cost buys
    const bool book = item == gen::item::kBook;
    // (The jar's enchantments fit; of a pack's there may be a thousand.)
    Chosen few[kMostChosen];
    std::vector<Chosen> many;
    if (UNLIKELY(options.size() > kMostChosen)) many.resize(options.size());
    Chosen* const available = many.empty() ? few : many.data();
    u32 n = 0;
    for (u32 k = 0; k < options.size(); ++k) {
        const u16 e = options[k];
        const rows::Enchantment& info = rows::kEnchantments[e];
        const bool primary = in_set(info.supported, item) && (info.primary == rows::kNone || in_set(info.primary, item));
        if (!primary && !book) continue;
        for (i32 lv = info.max_level; lv >= 1; --lv) {
            if (cost < java_add(info.min_base, java_mul(info.min_per, lv - 1)) ||
                cost > java_add(info.max_base, java_mul(info.max_per, lv - 1)))
                continue;
            available[n++] = {e, static_cast<u8>(lv)};
            break;
        }
    }
    if (n == 0) return 0;
    u32 made_here = 0;
    // WeightedRandom.getRandomItem
    const auto pick = [&] {
        i32 total = 0;
        for (u32 k = 0; k < n; ++k) total += rows::kEnchantments[available[k].enchantment].weight;
        if (total == 0) return;
        i32 index = r.next_int(r.user, total);
        for (u32 k = 0; k < n; ++k) {
            index -= rows::kEnchantments[available[k].enchantment].weight;
            if (index < 0) {
                results[made_here++] = available[k];
                return;
            }
        }
    };
    pick();
    while (r.next_int(r.user, 50) <= cost) {
        if (made_here != 0) {  // filterCompatibleEnchantments: what does not go with the last one is out
            const u32 last = results[made_here - 1].enchantment;
            n = static_cast<u32>(
                std::remove_if(available, available + n, [&](const Chosen& c) { return !compatible(last, c.enchantment); }) -
                available);
        }
        if (n == 0 || made_here == kMostChosen) break;
        pick();
        cost /= 2;
    }
    return made_here;
}

void enchant_stack(ItemStack& s, u32 enchantment, i32 level) { enchant(s, enchantment, level); }
void set_enchantment(ItemStack& s, u32 enchantment, i32 level, bool add) {
    update_enchantments(s, [&](Enchantments& all) {
        const i64 to = static_cast<i32>(static_cast<u32>(add ? all.get(enchantment) : 0) + static_cast<u32>(level));
        all.set(enchantment, static_cast<i32>(std::clamp<i64>(to, 0, 255)));  // Mth.clamp(..., 0, 255)
    });
}

namespace {

struct Run {
    const Context& ctx;
    Drop* out;
    u32 cap = kMaxDrops;
    u32 made = 0;
    // LootItemFunction.decorate, nested: the functions a stack goes through once it is made - its
    // entry's first, which are on top.
    struct Funcs {
        u32 first, n;
    };
    Funcs chain[12] = {};  // (a mob's weapon table names one of armour, which has tables written into it: three deep)
    u32 depth = 0;

    float next_float() { return ctx.next_float(ctx.user); }
    i32 next_int(i32 bound) { return static_cast<i32>(ctx.next_int(ctx.user, static_cast<u32>(bound))); }
    // Mth.nextInt(random, min, max): no draw where there is nothing to choose.
    i32 next_between(i32 lo, i32 hi) { return lo >= hi ? lo : next_int(hi - lo + 1) + lo; }
    u32 level(u32 enchantment) { return ctx.tool->enchantment_level(enchantment); }
    // EnchantmentHelper.getEnchantmentLevel(enchantment, killer): of what a living killer holds (the
    // generator sees to it that the enchantment is one of the main hand).
    u32 killers_level(u32 enchantment) {
        const Who* killer = ctx.who[1];
        return killer && killer->living && killer->mainhand ? killer->mainhand->enchantment_level(enchantment) : 0;
    }

    // LootItemCondition.test. `of` and `first`: the state a MatchBlock is asked about, and the
    // first state of its block - the block that drops, or the one a LocationCheck looks at.
    bool test(u32 id, BlockState of, u32 first) {
        if (id == rows::kNone) return true;
        const rows::Cond& c = rows::kConds[id];
        switch (c.kind) {
            case rows::cond::kAllOf:
                for (u32 i = 0; i < c.n; ++i)
                    if (!test(rows::kRefs[c.a + i], of, first)) return false;
                return true;
            case rows::cond::kAnyOf:
                for (u32 i = 0; i < c.n; ++i)
                    if (test(rows::kRefs[c.a + i], of, first)) return true;
                return false;
            case rows::cond::kInverted: return !test(c.a, of, first);
            case rows::cond::kSurvivesExplosion:  // ExplosionCondition.test
                return !ctx.explosion_radius || next_float() <= 1.0f / *ctx.explosion_radius;
            case rows::cond::kMatchBlock: return (of - first) / c.a % c.b == c.c;
            case rows::cond::kMatchTool: {  // ItemPredicate: of these items, with these enchantments
                if (c.a != rows::kNone) {
                    const rows::ItemSet& set = rows::kItemSets[c.a];
                    const u16* items = rows::kSetItems.data() + set.first;
                    if (!std::binary_search(items, items + set.n, static_cast<u16>(ctx.tool->item()))) return false;
                }
                for (u32 i = 0; i < c.n; ++i)
                    if (level(rows::kEnchanted[c.b + i].enchantment) < rows::kEnchanted[c.b + i].min) return false;
                return true;
            }
            case rows::cond::kTableBonus: return next_float() < rows::kFloats[c.b + std::min<u32>(level(c.a), c.n - 1u)];
            case rows::cond::kRandomChance: return next_float() < rows::kFloats[c.a];
            case rows::cond::kLocationCheck: {
                const BlockState there = ctx.block_above(ctx.user, static_cast<i16>(c.a));
                return world::block_of(there) == c.b && test(c.c, there, world::block_info(c.b).first_state);
            }
            case rows::cond::kEntity: return ctx.entity;
            // LocationCheck of a biome: nowhere (no ORIGIN) it does not hold.
            case rows::cond::kBiome: return ctx.biome >= 0 && static_cast<u32>(ctx.biome) == c.a;
            // ---- of an entity's table
            case rows::cond::kKilledByPlayer: return ctx.by_player;
            case rows::cond::kChanceEnchanted: {  // LootItemRandomChanceWithEnchantedBonusCondition
                const i32 lv = static_cast<i32>(killers_level(c.a));
                // LevelBasedValue.Linear.calculate: "base + perLevelAboveFirst * (float)(level - 1)"
                const float chance =
                    lv > 0 ? rows::kFloats[c.b + 1] + rows::kFloats[c.b + 2] * static_cast<float>(lv - 1) : rows::kFloats[c.b];
                return next_float() < chance;
            }
            case rows::cond::kDamageTag: return ((ctx.damage_tags >> c.a) & 1) == c.b;
            // FishingHookPredicate.matches: "inOpenWater.get() == hook.isOpenWaterFishing()" - of what is a hook.
            case rows::cond::kOpenWater: return ctx.who[c.n] && ctx.who[c.n]->open_water == static_cast<i32>(c.a);
            case rows::cond::kEntityType:
            case rows::cond::kEntityVehicle:
            case rows::cond::kEntityFlag:
            case rows::cond::kRaider:
            case rows::cond::kSlimeSize:
            case rows::cond::kSheep:
            case rows::cond::kFrogVariant:
            case rows::cond::kVariant:
            case rows::cond::kMainhandEnchanted: {  // EntityPredicate.matches: of nobody, never
                const Who* who = ctx.who[c.n];
                if (!who) return false;
                switch (c.kind) {
                    case rows::cond::kEntityType:
                    case rows::cond::kEntityVehicle: {
                        const u32 type = c.kind == rows::cond::kEntityType ? who->type : who->vehicle;
                        const rows::ItemSet& set = rows::kItemSets[c.a];
                        const u16* types = rows::kSetItems.data() + set.first;
                        return type <= 0xFFFF && std::binary_search(types, types + set.n, static_cast<u16>(type));
                    }
                    case rows::cond::kEntityFlag: return (c.a == 0 ? who->on_fire : who->baby) == (c.b != 0);
                    case rows::cond::kSlimeSize:
                        return who->slime_size >= static_cast<i32>(c.a) &&
                               (c.b == rows::kNone || who->slime_size <= static_cast<i32>(c.b));
                    case rows::cond::kSheep:
                        return (c.a == rows::kNone || who->sheep_color == c.a) && (c.b == 2 || who->sheared == (c.b != 0));
                    case rows::cond::kFrogVariant: return who->frog_variant == c.a;
                    case rows::cond::kVariant: return who->variant == c.a;
                    case rows::cond::kMainhandEnchanted: {  // ItemEnchantmentsPredicate: any of the set, at any level
                        if (!who->mainhand) return false;
                        const rows::ItemSet& set = rows::kItemSets[c.a];
                        for (u32 i = 0; i < set.n; ++i)
                            if (who->mainhand->enchantment_level(rows::kSetItems[set.first + i]) > 0) return true;
                        return false;
                    }
                    // "raider.hasRaid() == hasRaid && raider.isCaptain() == isCaptain"
                    case rows::cond::kRaider: return who->raider == static_cast<i32>(c.a | c.b << 1);
                    default: return false;
                }
            }
            default: return false;
        }
    }
    bool test(u32 id) {
        const BlockState state = ctx.state;
        return test(id, state, world::block_info_of(state).first_state);
    }

    // LootItemFunction.decorate over a list: each function that its condition lets through.
    void apply(Drop& d, u32 first, u32 n) {
        for (u32 i = 0; i < n; ++i) {
            const rows::Func& f = rows::kFuncs[rows::kRefs[first + i]];
            if (!test(f.cond)) continue;
            switch (f.kind) {
                case rows::func::kSetCount: {
                    i32 v = f.a;
                    if (f.how == rows::number::kUniform) {  // Mth.nextInt(random, min, max)
                        v = f.a >= f.b ? f.a : f.a + next_int(f.b - f.a + 1);
                    } else if (f.how == rows::number::kBinomial) {
                        v = 0;
                        for (i32 k = 0; k < f.a; ++k) v += next_float() < rows::kFloats[f.c];
                    }
                    d.count = (f.add ? count_of(d) : 0) + v;
                    break;
                }
                case rows::func::kApplyBonus: {  // ApplyBonusCount's formulas
                    const i32 lv = static_cast<i32>(level(static_cast<u32>(f.b)));
                    if (f.how == rows::number::kOreDrops) {
                        if (lv > 0) d.count *= std::max(next_int(lv + 2) - 1, 0) + 1;
                    } else if (f.how == rows::number::kUniformBonus) {
                        d.count += next_int(f.a * lv + 1);  // (a draw at level 0 too)
                    } else {
                        for (i32 k = 0; k < lv + f.a; ++k) d.count += next_float() < rows::kFloats[f.c];
                    }
                    break;
                }
                case rows::func::kLimitCount: d.count = std::clamp(d.count, static_cast<i32>(f.a), static_cast<i32>(f.b)); break;
                case rows::func::kCopyName: d.named = true; break;
                case rows::func::kCopyComponents: d.copies = static_cast<u16>(f.a), d.copies_at = f.c; break;
                case rows::func::kCopyState: d.state_property = static_cast<u8>(f.a + 1); break;
                case rows::func::kLootingBonus: {  // EnchantedCountIncreaseFunction: nothing, and no draw, without the
                                                   // enchantment
                    const i32 lv = static_cast<i32>(killers_level(static_cast<u32>(f.a)));
                    if (lv == 0) break;
                    // UniformGenerator.getFloat: Mth.randomBetween(random, min, max)
                    const float lo = rows::kFloats[f.c], hi = rows::kFloats[f.c + 1];
                    const float addition = static_cast<float>(lv) * (lo + next_float() * (hi - lo));
                    d.count = count_of(d) + static_cast<i32>(std::floor(addition + 0.5f));  // grow(Math.round(...))
                    if (f.b != 0 && d.count > 0 && d.count > f.b) d.count = f.b;            // limitSize
                    break;
                }
                case rows::func::kSmelt: {  // SmeltItemFunction: what a furnace makes of it, as many
                    if (d.count <= 0) break;
                    const item::Smelting by = item::smelting(d.item);
                    const ItemStack one =
                        item::cooked(by);  // "result.copyWithCount(Math.min(newCount, result.getMaxStackSize()))"
                    if (one.empty()) break;
                    d.count = static_cast<i32>(std::min<i64>(i64{d.count} * by.count, one.max_stack()));
                    d.item = one.item();
                    d.shaped = one.has_patch() ? one.with_count(1) : ItemStack();
                    break;
                }
                case rows::func::kSetPotion: d.potion = static_cast<u16>(f.a); break;
                case rows::func::kOminousAmplifier:  // Mth.nextInt(random, min, max)
                    d.amplifier = static_cast<i16>(f.a >= f.b ? f.a : f.a + next_int(f.b - f.a + 1));
                    break;
                // ---- of a container's table: a whole stack is shaped
                case rows::func::kSetDamage: {  // SetItemDamageFunction
                    ItemStack stack = take(d);
                    if (stack.damageable()) {
                        const i32 most = item::max_damage(stack);
                        const float base =
                            f.add ? 1.0f - static_cast<float>(item::damage_value(stack)) / static_cast<float>(most) : 0.0f;
                        const float lo = rows::kFloats[f.c], hi = rows::kFloats[f.c + 1];
                        float left = lo;  // Mth.nextFloat(random, min, max)
                        if (f.how == rows::number::kUniform && lo < hi) left = next_float() * (hi - lo) + lo;
                        const float sum = left + base;
                        const float pct = 1.0f - (sum < 0.0f ? 0.0f : std::min(sum, 1.0f));  // Mth.clamp
                        const i32 damage = static_cast<i32>(std::floor(pct * static_cast<float>(most)));
                        set_varint(stack, item::component::kDamage, static_cast<u32>(std::clamp(damage, 0, most)));
                    }
                    put(d, std::move(stack));
                    break;
                }
                case rows::func::kEnchantRandomly: {  // EnchantRandomlyFunction
                    const rows::List& options = rows::kLists[f.a];
                    const bool book = d.item == gen::item::kBook;
                    const bool check = !book && f.add;          // "shouldCheckCompatibility": Enchantment.canEnchant
                    u16 fits[proto::reg::enchantment::kCount];  // (the options are a row's of the jar's)
                    u32 many = 0;
                    for (u32 k = 0; k < options.n && many < std::size(fits); ++k) {
                        const u16 e = rows::kRefs[options.first + k];
                        if (!check || (d.item != 0 && in_set(rows::kEnchantments[e].supported, d.item))) fits[many++] = e;
                    }
                    if (many == 0) break;  // Util.getRandomSafe: of nothing, nothing - and no draw
                    const u32 e = fits[next_int(static_cast<i32>(many))];
                    const i32 lv = next_between(1, rows::kEnchantments[e].max_level);
                    ItemStack stack = take(d);
                    if (book) {  // "new ItemStack(Items.ENCHANTED_BOOK)": one, whatever the book was
                        stack = ItemStack(gen::item::kEnchantedBook, 1);
                        d.count = 1;
                    }
                    enchant(stack, e, lv);
                    put(d, std::move(stack));
                    // "(2 + random.nextInt(5 + level * 10)) + 3 * level", where ADDITIONAL_COST_COMPONENT_ALLOWED
                    if (f.b && ctx.priced) d.extra_cost = (2 + next_int(5 + lv * 10)) + 3 * lv;
                    break;
                }
                case rows::func::kEnchantWithLevels: {  // EnchantWithLevelsFunction, EnchantmentHelper.enchantItem
                    const i32 cost = f.how == rows::number::kUniform ? next_between(f.a, f.b) : f.a;
                    Chosen chosen[kMostChosen];
                    const Draws draws{this, [](void* u, i32 bound) { return static_cast<Run*>(u)->next_int(bound); },
                                      [](void* u) { return static_cast<Run*>(u)->next_float(); }};
                    const u32 value = d.item < std::size(rows::kEnchantable) ? rows::kEnchantable[d.item] : 0;
                    const u32 got = select_enchantments(draws, d.item, value, cost, f.c, chosen);
                    ItemStack stack = take(d);
                    if (d.item == gen::item::kBook) {
                        stack = ItemStack(gen::item::kEnchantedBook, 1);
                        d.count = 1;
                    }
                    for (u32 k = 0; k < got; ++k) enchant(stack, chosen[k].enchantment, chosen[k].level);
                    put(d, std::move(stack));
                    if (f.add && ctx.priced && cost > 0) d.extra_cost = cost;
                    break;
                }
                case rows::func::kSetEnchantment: {  // SetEnchantmentsFunction
                    ItemStack stack = take(d);
                    // "transmuteCopy(Items.ENCHANTED_BOOK)": the same stack of another item
                    if (stack.item() == gen::item::kBook)
                        stack = ItemStack(gen::item::kEnchantedBook, 1,
                                          item::sanitized(gen::item::kEnchantedBook, retained(stack.patch())));
                    update_enchantments(stack, [&](Enchantments& all) {
                        all.set(static_cast<u32>(f.a),
                                std::clamp((f.add ? static_cast<i32>(all.get(static_cast<u32>(f.a))) : 0) + f.b, 0, 255));
                    });
                    put(d, std::move(stack));
                    break;
                }
                case rows::func::kSetStewEffect: {  // SetStewEffectFunction
                    if (d.item != gen::item::kSuspiciousStew || f.a == 0) break;
                    const rows::Stew& entry = rows::kStews[f.c + next_int(f.a)];  // Util.getRandom
                    i32 duration = next_between(entry.lo, entry.hi);
                    if (!gen::effect::kInfo[entry.effect].instantaneous) duration *= 20;
                    ItemStack stack = take(d);
                    // SuspiciousStewEffects.withEffectAdded: the list (a count, then effect and duration each) and one more
                    const item::Patches::Found had = item::effective(stack, item::component::kSuspiciousStewEffects);
                    std::span<const u8> rest;
                    u32 count = 0;
                    if (had.state == item::Patches::State::kSet)
                        rest = had.value.subspan(get_varint_slow(had.value.data(), had.value.data() + had.value.size(), count));
                    base::ByteBuf value;
                    u8* p = value.reserve(rest.size() + 32);
                    p = put_varint(p, count + 1);
                    p = std::copy(rest.begin(), rest.end(), p);
                    p = put_varint(put_varint(p, entry.effect), static_cast<u32>(duration));
                    value.commit(p);
                    set_component(stack, item::component::kSuspiciousStewEffects, {value.data, value.len});
                    put(d, std::move(stack));
                    break;
                }
                case rows::func::kSetInstrument: {  // SetInstrumentFunction: HolderSet.getRandomElement
                    if (f.a == 0) break;
                    const std::string_view name = rows::kInstruments[f.c + next_int(f.a)];
                    const u32 instrument = reg::find(reg::registries[reg::instrument::kRegistry], name);
                    if (instrument == reg::kGone) break;
                    ItemStack stack = take(d);
                    // InstrumentComponent, a Holder: the entry's id and one
                    set_varint(stack, item::component::kInstrument, instrument + 1);
                    put(d, std::move(stack));
                    break;
                }
                case rows::func::kSetName: {  // SetNameFunction, with nobody to resolve the text by
                    const rows::Name& name = rows::kNames[f.a];
                    base::ByteBuf value;
                    if (item::check_value(name.component, {rows::kNameBytes + name.at, name.len}, value) != item::Verdict::kOk)
                        break;
                    ItemStack stack = take(d);
                    set_component(stack, name.component, {value.data, value.len});
                    put(d, std::move(stack));
                    break;
                }
                case rows::func::kSetComponent: {  // SetComponentsFunction, of one component: its value as its codec reads it
                    const rows::Name& name = rows::kNames[f.a];
                    nbt::Doc doc;
                    base::ByteBuf value;
                    if (doc.parse({rows::kNameBytes + name.at, name.len}, nbt::Form::kNameless, nbt::kTrusted) !=
                            nbt::Error::kNone ||
                        item::value_from_nbt(name.component, doc.root(), value) != item::Verdict::kOk)
                        break;
                    ItemStack stack = take(d);
                    set_component(stack, name.component, {value.data, value.len});
                    put(d, std::move(stack));
                    break;
                }
                case rows::func::kFiltered: {  // FilteredFunction: an ItemPredicate of an item and one component
                    if (passes(d, f.how, rows::kRefs[f.c]))
                        apply(d, f.c + 1u, static_cast<u32>(f.a));
                    else
                        apply(d, f.c + 1u + static_cast<u32>(f.a), static_cast<u32>(f.b));
                    break;
                }
                case rows::func::kSetRandomPotion:  // SetRandomPotionFunction: HolderSet.getRandomElement
                    if (f.a != 0) d.potion = rows::kRefs[f.c + static_cast<u32>(next_int(f.a))];
                    break;
                case rows::func::kSetRandomDyes: {  // SetRandomDyesFunction: how many, then each (DyeColor.VALUES)
                    i32 rolls = f.a;
                    for (i32 k = 0; k < f.b; ++k) rolls += next_float() < rows::kFloats[f.c];
                    u8 dyes[8];
                    u32 many = 0;
                    for (i32 k = 0; k < rolls && many < std::size(dyes); ++k) dyes[many++] = static_cast<u8>(next_int(16));
                    if (many == 0) break;
                    put(d, item::with_dyes(take(d), {dyes, many}));
                    d.count = std::min(d.count, 1);  // "itemStack.copyWithCount(1)"
                    break;
                }
                case rows::func::kDiscard: d = Drop{0, 0, false}; break;  // DiscardItem: ItemStack.EMPTY
                case rows::func::kExplorationMap: {                       // ExplorationMapFunction
                    if (d.item == 0 || d.count <= 0 || ctx.biome < 0 || !ctx.make_map) break;
                    ItemStack stack = take(d);
                    stack = ctx.make_map(ctx.user, static_cast<u32>(f.a), stack);
                    put(d, std::move(stack));
                    break;
                }
                case rows::func::kExplosionDecay: {  // ApplyExplosionDecay.run: each of the stack by itself
                    if (!ctx.explosion_radius) break;
                    const float probability = 1.0f / *ctx.explosion_radius;
                    i32 left = 0;
                    for (i32 k = 0; k < d.count; ++k) left += next_float() <= probability;
                    d.count = left;
                    break;
                }
                // What a block entity that is kept as its tag would give its stack - what a shulker box holds - is not
                // read: such a block drops as a plain stack.
                case rows::func::kCopyUnread:
                default: break;
            }
        }
    }

    // ItemPredicate.test of a FilteredFunction: of that item (kNone: of any), and what the filter says of its components.
    static bool passes(const Drop& d, u32 filter, u32 item) {
        if (d.item == 0 || d.count <= 0 || (item != rows::kNone && d.item != item)) return false;
        const ItemStack stack = stack_of(d);
        const u32 type = filter == rows::filter::kMapId          ? item::component::kMapId
                         : filter == rows::filter::kDyedColor    ? item::component::kDyedColor
                         : filter == rows::filter::kEnchantments ? item::component::kEnchantments
                                                                 : item::component::kStoredEnchantments;
        const item::Patches::Found has = item::effective(stack, type);
        if (has.state != item::Patches::State::kSet) return false;
        // (ItemEnchantments: the value begins with how many there are.)
        return filter < rows::filter::kEnchantments || (!has.value.empty() && has.value[0] != 0);
    }

    // One of the drop as a stack, for a function that shapes a stack - and back. (The count stays
    // the drop's.)
    static ItemStack take(Drop& d) {
        ItemStack stack = stack_of(d);
        d.potion = 0xFFFF, d.amplifier = -1;
        return stack;
    }
    static void put(Drop& d, ItemStack&& stack) {
        if (d.item == 0 || stack.empty()) return;  // (of ItemStack.EMPTY there is nothing to shape)
        d.item = stack.item();
        d.shaped = stack.with_count(1);
    }
    static item::PatchId retained(item::PatchId id) {
        if (id) item::patches().retain(id);
        return id;
    }

    // A stack is made: through the functions it is behind, the nearest first, and out.
    void emit(u32 item) {
        Drop d{item, 1, false};
        for (u32 i = depth; i-- != 0;) apply(d, chain[i].first, chain[i].n);
        if (made < cap) out[made++] = std::move(d);
    }

    // What LootPoolEntryContainer.expand hands the pool: an entry that can make something, and
    // what it weighs. (An expanded tag is an entry an item.)
    struct Valid {
        u16 entry;
        u16 item;  // of a kTagItems entry
        i32 weight;
    };
    static constexpr u32 kMaxValid = std::max(16u, rows::kMaxPoolEntries);
    void expand(u32 id, Valid* valid, u32& n) {
        const rows::Entry& e = rows::kEntries[id];
        if (!test(e.cond)) return;
        if (e.kind == rows::entry::kAlternatives) {  // AlternativesEntry: the first child that expands
            for (u32 i = 0; i < e.n; ++i) {
                const u32 before = n;
                expand(rows::kRefs[e.refs + i], valid, n);
                if (n != before) return;
            }
            return;
        }
        // LootPoolEntry.getWeight: "Math.max(Mth.floor((float) weight + (float) quality * luck), 0)" - and of none it is no entry
        // ("if (weight > 0)").
        i32 weight = e.weight;
        if (UNLIKELY(e.quality != 0))
            weight = floor_int(static_cast<double>(static_cast<float>(e.weight) + static_cast<float>(e.quality) * ctx.luck));
        if (weight <= 0) return;
        if (e.kind == rows::entry::kTagItems) {
            for (u32 i = 0; i < e.n && n < kMaxValid; ++i) valid[n++] = {static_cast<u16>(id), rows::kRefs[e.refs + i], weight};
            return;
        }
        if (n < kMaxValid) valid[n++] = {static_cast<u16>(id), 0, weight};
    }
    // LootPoolEntry.createItemStack
    void create(const Valid& v) {
        const rows::Entry& e = rows::kEntries[v.entry];
        switch (e.kind) {
            case rows::entry::kItem:
                chain[depth++] = {e.refs, e.n};
                emit(e.a);
                --depth;
                break;
            case rows::entry::kTagItems: emit(v.item); break;
            case rows::entry::kTable:  // NestedLootTable: what that table makes goes through this entry's functions
                chain[depth++] = {e.refs, e.n};
                run(rows::kTables[e.a]);
                --depth;
                break;
            case rows::entry::kDynamic: {  // DynamicLoot: its block entity's to make - the sherds of a pot
                Drop d{0, 1, false};
                d.dynamic = true;
                if (made < cap) out[made++] = std::move(d);
                break;
            }
            default: break;  // (kEmpty: nothing)
        }
    }
    // LootPool.addRandomItem
    void roll(const rows::Pool& pool) {
        Valid valid[kMaxValid];
        u32 n = 0;
        for (u32 i = 0; i < pool.nentries; ++i) expand(rows::kRefs[pool.entries + i], valid, n);
        i32 total = 0;
        for (u32 i = 0; i < n; ++i) total += valid[i].weight;
        if (total == 0 || n == 0) return;
        if (n == 1) return create(valid[0]);
        i32 index = next_int(total);
        for (u32 i = 0; i < n; ++i) {
            index -= valid[i].weight;
            if (index < 0) return create(valid[i]);
        }
    }
    // LootTable.getRandomItemsRaw
    void run(const rows::Table& table) {
        if (depth + 3 > std::size(chain)) return;  // (tables in tables, deeper than any of the jar's)
        chain[depth++] = {table.funcs, table.nfuncs};
        for (u32 i = 0; i < table.npools; ++i) {
            const rows::Pool& pool = rows::kPools[table.pools + i];
            if (!test(pool.cond)) continue;  // LootPool.addRandomItems
            chain[depth++] = {pool.funcs, pool.nfuncs};
            i32 rolls = pool.rolls_min;
            if (pool.rolls_max > pool.rolls_min) rolls += next_int(pool.rolls_max - pool.rolls_min + 1);
            for (i32 r = 0; r < rolls; ++r) roll(pool);
            --depth;
        }
        --depth;
    }
};

// Util.shuffle
template <typename T>
void shuffle(std::vector<T>& list, const Draws& r) {
    for (usize i = list.size(); i > 1; --i)
        std::swap(list[i - 1], list[static_cast<usize>(r.next_int(r.user, static_cast<i32>(i)))]);
}

}  // namespace

static_assert(rows::kMaxBlockDrops <= kMaxDrops && rows::kMaxEntityDrops <= kMaxDrops);

ItemStack stack_of(const Drop& d) {
    if (d.item == 0) return {};
    ItemStack stack = d.shaped.empty() ? ItemStack(d.item, 1) : d.shaped;
    if (d.potion != 0xFFFF) {  // PotionContents.EMPTY.withPotion: the potion, no colour, no effects, no name
        u8 value[16];          // (put_varint stores eight bytes, whatever the number's length)
        u8* p = value;
        *p++ = 1;
        p = put_varint(p, d.potion);
        *p++ = 0, *p++ = 0, *p++ = 0;
        set_component(stack, item::component::kPotionContents, {value, static_cast<usize>(p - value)});
    }
    if (d.amplifier >= 0) set_varint(stack, item::component::kOminousBottleAmplifier, static_cast<u32>(d.amplifier));
    return stack;
}

void split(const Drop& d, std::vector<ItemStack>& out) {
    if (d.count <= 0 || d.item == 0) return;
    const ItemStack stack = stack_of(d);
    const i32 most = static_cast<i32>(stack.max_stack());
    for (i32 left = d.count; left > 0; left -= most) out.push_back(stack.with_count(static_cast<u32>(std::min(left, most))));
}

ItemStack goat_horn(u32 instrument) {
    ItemStack stack(gen::item::kGoatHorn, 1);
    set_varint(stack, item::component::kInstrument, instrument + 1);  // InstrumentComponent, a Holder: the entry's id and one
    return stack;
}

bool shape(const Context& ctx, u32 funcs, u32 n, Drop& d) {
    Run run{ctx, nullptr};
    run.apply(d, funcs, n);
    return d.item != 0 && d.count > 0;
}

i32 chest_table(std::string_view name) {
    const auto* const at = std::lower_bound(std::begin(rows::kChests), std::end(rows::kChests), name,
                                            [](const rows::Chest& c, std::string_view n) { return c.name < n; });
    return at != std::end(rows::kChests) && at->name == name ? static_cast<i32>(at - rows::kChests) : -1;
}
bool makes_maps(u32 index) { return index < std::size(rows::kChests) && rows::kChests[index].maps; }
std::string_view chest_table_name(u32 index) {
    return index < std::size(rows::kChests) ? rows::kChests[index].name : std::string_view();
}

u32 named_table(std::string_view name) {
    if (const i32 chest = chest_table(name); chest >= 0) return rows::kChests[chest].table;
    for (const rows::Chest& worn : rows::kEquipment)
        if (worn.name == name) return worn.table;
    return 0;
}
std::string_view equipment_table_name(u32 index) {
    return index < std::size(rows::kEquipment) ? rows::kEquipment[index].name : std::string_view();
}

void table_stacks(const Context& ctx, u32 table, std::vector<ItemStack>& out) {
    if (!table) return;
    static_assert(rows::kMaxWornDrops <= rows::kMaxChestDrops);
    Drop drops[rows::kMaxChestDrops];
    Run run{ctx, drops, rows::kMaxChestDrops};
    run.run(rows::kTables[table]);
    for (u32 i = 0; i < run.made; ++i) {
        const Drop& d = drops[i];
        if (d.item == 0 || d.count <= 0) continue;  // (an empty stack is in vanilla's list until the next step takes it out)
        const ItemStack stack = stack_of(d);
        const i32 most = static_cast<i32>(stack.max_stack());
        for (i32 left = d.count; left > 0; left -= most) out.push_back(stack.with_count(static_cast<u32>(std::min(left, most))));
    }
}

void fill(const Context& ctx, u32 table, ItemStack* slots, u32 n) {
    if (table >= std::size(rows::kChests)) return;
    // ---- getRandomItems: what the table makes, through createStackSplitter - more than a stack holds as several
    std::vector<ItemStack> stacks;
    table_stacks(ctx, rows::kChests[table].table, stacks);
    struct Source {
        const Context& ctx;
    } source{ctx};
    const Draws draws{&source,
                      [](void* user, i32 bound) {
                          const Context& c = static_cast<Source*>(user)->ctx;
                          return static_cast<i32>(c.next_int(c.user, static_cast<u32>(bound)));
                      },
                      [](void* user) {
                          const Context& c = static_cast<Source*>(user)->ctx;
                          return c.next_float(c.user);
                      }};
    spread(
        std::move(stacks), draws,
        [](void* user) {
            const Context& c = static_cast<Source*>(user)->ctx;
            return c.next_bool(c.user);
        },
        slots, n);
}

void spread(std::vector<ItemStack>&& stacks, const Draws& r, bool (*next_bool)(void* user), ItemStack* slots, u32 n) {
    // ---- getAvailableSlots: the empty ones, shuffled
    std::vector<u32> available;
    for (u32 i = 0; i < n; ++i)
        if (slots[i].empty()) available.push_back(i);
    shuffle(available, r);
    // ---- shuffleAndSplitItems: while there is room, a stack of several is parted in two
    std::vector<ItemStack> result, splittable;
    for (ItemStack& stack : stacks) (stack.count() > 1 ? splittable : result).push_back(std::move(stack));
    const auto between = [&](i32 lo, i32 hi) { return lo >= hi ? lo : r.next_int(r.user, hi - lo + 1) + lo; };
    while (static_cast<i64>(available.size()) - static_cast<i64>(result.size()) - static_cast<i64>(splittable.size()) > 0 &&
           !splittable.empty()) {
        const i32 which = between(0, static_cast<i32>(splittable.size()) - 1);
        ItemStack stack = std::move(splittable[static_cast<usize>(which)]);
        splittable.erase(splittable.begin() + which);
        const i32 remove = between(1, static_cast<i32>(stack.count()) / 2);
        ItemStack copy = stack.split(static_cast<u32>(remove));
        const bool again = stack.count() > 1 && next_bool(r.user);
        (again ? splittable : result).push_back(std::move(stack));
        const bool copy_again = copy.count() > 1 && next_bool(r.user);
        (copy_again ? splittable : result).push_back(std::move(copy));
    }
    for (ItemStack& stack : splittable) result.push_back(std::move(stack));
    shuffle(result, r);
    // ---- each into the last of the slots that are left; with none left, the rest is not put anywhere
    for (ItemStack& stack : result) {
        if (available.empty()) return;
        slots[available.back()] = std::move(stack);
        available.pop_back();
    }
}

u32 block_loot(const Context& ctx, Drop out[kMaxDrops]) {
    const u32 table = rows::kTableOf[world::block_of(ctx.state)];
    if (!table) return 0;
    Run run{ctx, out};
    run.run(rows::kTables[table]);
    return run.made;
}

u32 entity_loot(const Context& ctx, Drop out[kMaxDrops]) {
    const u32 table = ctx.who[0] ? rows::kEntityTable[ctx.who[0]->type] : 0;
    if (!table) return 0;
    Run run{ctx, out};
    run.run(rows::kTables[table]);
    return run.made;
}

const u32 kCarvePumpkin = rows::kCarvePumpkin;
const u32 kHarvestCaveVine = rows::kHarvestCaveVine, kHarvestSweetBerryBush = rows::kHarvestSweetBerryBush;
u32 interact_table(u32 index) { return index < std::size(rows::kInteractTables) ? rows::kInteractTables[index] : 0; }

std::span<const u16> copied_types(u32 at, u32 count) { return {rows::kRefs + at, count}; }

u32 table_loot(const Context& ctx, u32 table, Drop out[kMaxDrops]) {
    if (!table) return 0;
    Run run{ctx, out};
    run.run(rows::kTables[table]);
    return run.made;
}

u32 chest_table_row(u32 index) { return index < std::size(rows::kChests) ? rows::kChests[index].table : 0; }

bool enchantment_supports(u32 enchantment, u32 item) { return in_set(rows::kEnchantments[enchantment].supported, item); }
bool enchantments_compatible(u32 a, u32 b) { return compatible(a, b); }
u32 enchantment_max_level(u32 enchantment) { return rows::kEnchantments[enchantment].max_level; }
u32 enchantment_anvil_cost(u32 enchantment) { return rows::kEnchantments[enchantment].anvil_cost; }
bool repairs(u32 item, u32 with) {
    const u32 set = item < std::size(rows::kRepairable) ? rows::kRepairable[item] : rows::kNone;
    return set != rows::kNone && in_set(set, with);
}
bool mends(const ItemStack& stack, const ItemStack& with) {
    if (UNLIKELY(stack.has_patch())) {
        const item::Patches::Found f = item::patches().find(stack.patch(), item::component::kRepairable);
        if (f.state == item::Patches::State::kRemoved) return false;
        if (f.state == item::Patches::State::kSet) {
            proto::Reader in(f.value);
            return !with.empty() && item::Holders(in, "minecraft:item").has(with.item());
        }
    }
    return repairs(stack.item(), with.item());
}

bool never_drops(const ItemStack& stack) { return item::enchantments_do(stack, proto::gen::combat::kDoesPreventEquipmentDrop); }

}  // namespace loot

// Block.getDrops(state, level, pos, blockEntity, breaker, tool) - or, of a table that is named
// (`interact`), Block.dropFromBlockInteractLootTable: the same questions, another table. The block entity is the one at
// `pos`: asked while it is still there.
void Game::block_drops(BlockState state, BlockPos pos, const ItemStack& tool, bool by_entity, std::vector<ItemStack>& out,
                       u32 interact, const float* radius, u32 breaker, bool gone) {
    if (UNLIKELY(Tables::any_changed(*this)))  // (a data pack has another table in the place of one of the jar's)
        if (const LootTable* const other = interact ? Tables::in_place_of_row(*this, interact)
                                                    : Tables::in_place_of(*this, jar_table_of_block(world::block_of(state))))
            return Tables::block(*this, *other, state, pos, tool, breaker, interact != 0, radius, gone, out);
    struct Asked {
        Game* game;
        BlockPos pos;
    } asked{this, pos};
    loot::Context ctx{state,
                      &tool,
                      by_entity,
                      &asked,
                      [](void* user, i32 dy) {
                          const Asked& a = *static_cast<Asked*>(user);
                          return a.game->state_for_client({a.pos.x, a.pos.y + dy, a.pos.z});
                      },
                      [](void* user) { return static_cast<Asked*>(user)->game->random_float(); },
                      [](void* user, u32 bound) { return static_cast<Asked*>(user)->game->random_int(bound); }};
    ctx.explosion_radius = radius;
    loot::Drop drops[loot::kMaxDrops];
    const u32 n = interact ? loot::table_loot(ctx, interact, drops) : loot::block_loot(ctx, drops);
    for (u32 i = 0; i < n; ++i) {
        if (drops[i].count <= 0) continue;  // nothing of it (a mushroom block, most times)
        if (drops[i].dynamic) {             // DecoratedPotBlock.getDrops: the sherds of the pot that stands there
            pot_sherds(pos, out);
            continue;
        }
        ItemStack stack(drops[i].item, 1);
        if (drops[i].named) name_after_block_entity(stack, pos);
        if (drops[i].copies) copy_block_entity_components(stack, pos, loot::copied_types(drops[i].copies_at, drops[i].copies));
        if (drops[i].state_property) copy_block_state(stack, state, drops[i].state_property - 1u);
        // LootTable.createStackSplitter: more than a stack holds comes as several.
        const i32 most = static_cast<i32>(stack.max_stack());
        for (i32 left = drops[i].count; left > 0; left -= most)
            out.push_back(stack.with_count(static_cast<u32>(std::min(left, most))));
    }
}

// CopyBlockState: "itemStack.update(BLOCK_STATE, EMPTY, c -> c.with(property, state))" - the property as the state
// has it, by its name, beside what the stack's BLOCK_STATE holds (of a stack a table made: nothing).
void Game::copy_block_state(ItemStack& stack, BlockState state, u32 property) {
    const u32 block = world::block_of(state);
    if (property >= world::block_property_count(block)) return;
    const world::BlockProperty p = world::block_property(block, property);
    const std::string_view value = p.values[(state - world::block_info(block).first_state) / p.stride % p.values.size()];
    // BlockItemStateProperties on the wire: a map of names to values.
    base::ByteBuf wire;
    u8* w = wire.reserve(16 + p.name.size() + value.size());
    w = put_varint(w, 1);
    w = put_str(w, p.name);
    w = put_str(w, value);
    wire.commit(w);
    item::PatchBuilder patch(stack.patch());
    patch.set(item::component::kBlockState, {wire.data, wire.len});
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) stack = ItemStack(stack.item(), stack.count(), item::sanitized(stack.item(), id));
}

// CopyComponentsFunction of a block entity's CUSTOM_NAME: what a chest, a barrel or a furnace was
// named, onto the stack it drops as.
void Game::name_after_block_entity(ItemStack& stack, BlockPos pos) {
    static constexpr u16 kName[] = {item::component::kCustomName};
    copy_block_entity_components(stack, pos, kName);  // server/blocks/heads.cpp
}

// LivingEntity.dropAllDeathLoot, of a mob: what its type's loot table gives (dropFromLootTable),
// then what it wears, by chance (Mob.dropCustomDeathLoot) - each as an item where it died
// (Entity.spawnAtLocation). A table asks who died, who did it (DamageSource.getEntity), what hit
// (getDirectEntity), what kind of damage it was, and whether a player's hit is remembered.
//
// The draws are the game's, not a sequence by the world's seed and the table's name
// (RandomSequences): what drops is the table's, which of it this time is not vanilla's.
void Game::drop_death_loot(u32 row, const entity::DamageSource& source) {
    const u32 np = static_cast<u32>(players_.size());
    if (row < np) return;  // (a player's table is of nothing, and what it carried is Game::drop_all's)
    const bool player_killed = vitals_of(row).by_player_time > 0;  // "lastHurtByPlayerMemoryTime > 0"
    if (!mob_drops_) return;
    // shouldDropLoot: "!isBaby() && getGameRules().get(MOB_DROPS)"
    if (const entity::Cold* c = ents_.cold(row); c && c->age < 0 && gen::entity_type::kInfo[ents_.type[row]].ageable) return;
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const u32 self = ents_.slot[row];  // (what drops are entities: the row is found again after them)
    const u32 killer = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    const entity::Handle whose = killer == kNone ? 0 : ents_.handle(killer);
    const entity::Cold* const own = ents_.cold(row);
    if (own && UNLIKELY(!own->death_table.empty())) {  // Mob.getLootTable: "this.lootTable.isPresent() ? this.lootTable : ..."
        const LootTable* const its = named_loot_table(library_.get(), own->death_table);
        if (its) drop_from_table_of(row, source, player_killed, *its);
    } else {
        drop_from_loot_table(row, source, player_killed, kNone);
    }

    // ---- Mob.dropCustomDeathLoot: what it holds and wears, each by its chance (Mob.dropChances) - if a player did it,
    // or whoever did it of what is preserved (a chance over 1).
    if ((row = ents_.by_slot(self)) == kNone) return;
    // ...and, behind it, its class's: Enderman.dropCustomDeathLoot - the block it carried (server/mobs/mob_enderman.cpp).
    const auto of_its_class = [&] {
        if (const u32 at = ents_.by_slot(self); at != kNone && UNLIKELY(ents_.type[at] == gen::entity_type::kEnderman))
            enderman_drops(at);
    };
    const entity::Cold* cold = ents_.cold(row);
    if (!cold) return of_its_class();
    // EnchantmentHelper.processEquipmentDropChance, where "source.getEntity() instanceof LivingEntity": of the effects
    // EQUIPMENT_DROPS, looting's alone - in a player's main hand ("requirements": the attacker is a player) - adds to a chance.
    float looting = 0.0f;
    if (killer != kNone && killer < np) {
        const ItemStack hand = players_[killer].menu.inv.selected_item();
        if (const u32 lv = hand.enchantment_level(rows::kDropsEnchantment); lv > 0)
            looting = rows::kDropsBase + rows::kDropsPerLevel * static_cast<float>(lv - 1);
    }
    ItemStack before[item::equip::kCount], now[item::equip::kCount];
    float chances[item::equip::kCount];
    bool changed = false;
    for (u32 slot = 0; slot < item::equip::kCount; ++slot)
        before[slot] = now[slot] = cold->worn[slot], chances[slot] = cold->drop_chance[slot];
    for (u32 slot = 0; slot < item::equip::kCount; ++slot) {  // EquipmentSlot.VALUES, in its order
        float chance = chances[slot];
        if (chance == 0.0f) continue;         // "if (dropChance != 0.0f)"
        const bool preserve = chance > 1.0f;  // DropChances.isPreserved
        if (beside(gen::combat::kDoesEquipmentDrops)) {
            if (const u32 by = whose ? ents_.resolve(whose) : kNone; by != kNone && living(by))
                chance = Enchants::drop_chance(*this, by, source, chance);
        } else if (looting != 0.0f) {
            chance = chance + looting;
        }
        ItemStack stack = now[slot];
        if (stack.empty()) continue;
        if (loot::never_drops(stack) || (!player_killed && !preserve)) continue;
        if (!(random_float() < chance)) continue;
        if (!preserve && stack.damageable()) {  // "maxDamage - random.nextInt(1 + random.nextInt(Math.max(maxDamage - 3, 1)))"
            const i32 most = item::max_damage(stack);
            const i32 inner = static_cast<i32>(random_int(static_cast<u32>(std::max(most - 3, 1))));
            const i32 damage = most - static_cast<i32>(random_int(static_cast<u32>(1 + inner)));
            u8 value[8];  // (as above)
            item::PatchBuilder patch(stack.patch());
            patch.set(item::component::kDamage,
                      {value, static_cast<usize>(put_varint(value, static_cast<u32>(std::clamp(damage, 0, most))) - value)});
            item::PatchId id = 0;
            if (patch.build(id) == item::Verdict::kOk) stack = ItemStack(stack.item(), stack.count(), id);
        }
        spawn_item(std::move(stack), x, y, z, 10);
        now[slot] = ItemStack();
        changed = true;
    }
    if (!changed || (row = ents_.by_slot(self)) == kNone) return of_its_class();
    entity::Cold& c = ents_.make_cold(row);
    for (u32 slot = 0; slot < item::equip::kCount; ++slot) c.worn[slot] = now[slot];
    equipment_changed(row, before, c.worn);  // setItemSlot(slot, ItemStack.EMPTY)
    tracker_.show_equipment(row, c.worn, out_.data());
    of_its_class();
}

// LivingEntity.dropFromLootTable(level, source, playerKilled, lootTable, ...), with Entity.spawnAtLocation for what is
// done with each stack: what `table` (a row of gen::loot::kTables; kNone: the table of the entity's type,
// EntityType.getDefaultLootTable) gives, as items where the entity is. `player_killed`: LAST_DAMAGE_PLAYER is the player
// whose hit it remembers, if there is one. How many stacks there were. (They are entities: the row is found again after.)
u32 Game::drop_from_loot_table(u32 row, const entity::DamageSource& source, bool player_killed, u32 table) {
    namespace dmg = gen::damage;
    const u32 np = static_cast<u32>(players_.size());
    // "getLastHurtByPlayer()": in whichever dimension that one is by now (Level.getPlayerInAnyDimension).
    entity::Ref& by = vitals_of(row).by_player;
    const bool killer_player = by.some && (referred(by) < np || others_.who(by.id) != nullptr);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    // A pack's table - or the jar's as it is written, where the mob has a seed of its own (getLootTableSeed): what a seed gives
    // is vanilla's to the last draw, and the rows do not draw as it does.
    const entity::Cold* const own = ents_.cold(row);
    const bool seeded = own && own->death_seed != 0;
    if (UNLIKELY(seeded || Tables::any_changed(*this))) {
        const u32 jar = table == kNone ? jar_table_of_type(ents_.type[row]) : Tables::jar_table_of_row(table);
        const LootTable* const other =
            seeded && jar != kNoTable ? &drawn_loot_table(library_.get(), jar_table_name(jar)) : Tables::in_place_of(*this, jar);
        if (other) return drop_from_table_of(row, source, player_killed, *other);
    }
    const u32 killer = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    const u32 direct = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);
    ItemStack held[3];
    loot::Who who[3];
    const auto fill = [&](u32 i, u32 r) -> const loot::Who* {
        if (r == kNone) return nullptr;
        loot::Who& w = who[i];
        w.type = ents_.type[r];
        w.living = living(r);
        const entity::Cold* c = ents_.cold(r);
        w.on_fire = on_fire(r);
        // (Whether it is young, what it sits on, a sheep's colour and whether it is shorn, a chicken's variant, a mooshroom's, a
        // frog's.)
        loot_who(r, w);
        held[i] = r < np ? players_[r].menu.inv.selected_item() : c ? c->worn[item::equip::kMainhand] : ItemStack();
        w.mainhand = &held[i];
        return &w;
    };
    static const ItemStack kNoTool;
    struct Asked {
        Game* game;
    } asked{this};
    loot::Context ctx{world::kAir,
                      &kNoTool,
                      true,
                      &asked,
                      [](void*, i32) { return world::kAir; },
                      [](void* user) { return static_cast<Asked*>(user)->game->random_float(); },
                      [](void* user, u32 bound) { return static_cast<Asked*>(user)->game->random_int(bound); }};
    ctx.who[0] = fill(0, row), ctx.who[1] = fill(1, killer), ctx.who[2] = fill(2, direct);
    ctx.damage_tags = dmg::kTypes[source.type].tags;
    ctx.by_player = player_killed && killer_player;  // LootContextParams.LAST_DAMAGE_PLAYER
    loot::Drop drops[loot::kMaxDrops];
    const u32 n = table == kNone ? loot::entity_loot(ctx, drops) : loot::table_loot(ctx, table, drops);
    u32 made = 0;
    for (u32 i = 0; i < n; ++i) {
        if (drops[i].count <= 0) continue;
        const ItemStack stack = loot::stack_of(drops[i]);
        if (UNLIKELY(item::broken(stack)))
            continue;  // Entity.spawnAtLocation: "if (itemStack.isEmpty() || itemStack.isBroken())"
        // LootTable.createStackSplitter, and Entity.spawnAtLocation of each: setDefaultPickUpDelay.
        const i32 most = static_cast<i32>(stack.max_stack());
        for (i32 left = drops[i].count; left > 0; left -= most, ++made)
            spawn_item(stack.with_count(static_cast<u32>(std::min(left, most))), x, y, z, 10);
    }
    return made;
}

// ...of a table that is no row: a pack's, or one that the mob itself names. "table.getRandomItems(params,
// this.getLootTableSeed(), itemStackConsumer)": by the seed it has, whichever the table is.
u32 Game::drop_from_table_of(u32 row, const entity::DamageSource& source, bool player_killed, const LootTable& table) {
    const entity::Cold* const own = ents_.cold(row);
    const i64 seed = own ? own->death_seed : 0;
    entity::Ref& by = vitals_of(row).by_player;
    // (A player who is in another dimension by now is nobody a predicate can ask here.)
    const u32 player = player_killed && by.some ? referred(by) : kNone;
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    std::vector<ItemStack> made;
    Tables::death(*this, table, row, source, player < players_.size() ? player : kNone, seed, made);
    for (ItemStack& stack : made) spawn_item(std::move(stack), x, y, z, 10);
    return static_cast<u32>(made.size());
}

// Block.dropResources: what the table gives is popped out of the block, and then the block's own
// spawnAfterBreak. `by_entity`: there is a breaker (a player's hand; nobody's, of a block that
// breaks by itself).
void Game::drop_resources(BlockState state, BlockPos pos, const ItemStack& tool, bool by_entity, u32 breaker) {
    drops_.clear();
    block_drops(state, pos, tool, by_entity, drops_, 0, nullptr, breaker);
    for (ItemStack& stack : drops_) pop_resource(pos, std::move(stack));  // (which drops no block: drops_ is not come back to)
    drops_.clear();
    spawn_after_break(state, pos, tool, breaker);
}

// BlockState.spawnAfterBreak, of the classes that have one: experience (`drop_experience`: not
// of a block an explosion took that no player set off), or a silverfish.
void Game::spawn_after_break(BlockState state, BlockPos pos, const ItemStack& tool, u32 by, bool drop_experience) {
    const u32 hook = item::mining_hook_of(world::block_of(state));
    if (LIKELY(hook == item::mining_hook::kNone)) return;
    if (hook == item::mining_hook::kExperience) {
        if (drop_experience) drop_block_experience(state, pos, tool, by);
        return;
    }
    if (hook != item::mining_hook::kInfested) return;
    if (!block_drops_) return;
    // InfestedBlock.spawnInfestation: a silverfish comes out, unless the tool keeps it in - in a puff of smoke
    // ("level.addFreshEntity(silverfish); silverfish.spawnAnim()": said of it once it is shown).
    // ("EntityTypes.SILVERFISH.create(level, TRIGGERED)": none in peace - EntityType.canSpawn.)
    if (item::prevents_infested_spawns(tool) || !can_spawn(gen::entity_type::kSilverfish) || ents_.full()) return;
    if (const u32 slot = summon(gen::entity_type::kSilverfish, pos.x + 0.5, pos.y, pos.z + 0.5); slot != kNone)
        entity_event_of_new(ents_.by_slot(slot), 20);  // EntityEvent.POOF
}

}  // namespace server
