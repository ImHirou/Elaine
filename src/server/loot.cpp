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
// the block entity's name. There is no EXPLOSION_RADIUS: nothing here explodes with decay, so
// whatever survives an explosion does and nothing decays.
#include "server/loot.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "item/components.hpp"
#include "item/recipes.hpp"
#include "item/tool.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
using item::ItemStack;
using world::BlockState;
namespace rows = gen::loot;
namespace block_kind = gen::block_kind;

namespace loot {

namespace {

// ItemStack.getCount: of a stack that is empty - no count, or less - none.
ALWAYS_INLINE i32 count_of(const Drop& d) { return d.count > 0 ? d.count : 0; }

struct Run {
    const Context& ctx;
    Drop* out;
    u32 made = 0;
    // LootItemFunction.decorate, nested: the functions a stack goes through once it is made - its
    // entry's first, which are on top.
    struct Funcs {
        u32 first, n;
    };
    Funcs chain[8];
    u32 depth = 0;

    float next_float() { return ctx.next_float(ctx.user); }
    i32 next_int(i32 bound) { return static_cast<i32>(ctx.next_int(ctx.user, static_cast<u32>(bound))); }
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
            case rows::cond::kSurvivesExplosion: return true;  // ExplosionCondition without a radius
            case rows::cond::kMatchBlock: return (of - first) / c.a % c.b == c.c;
            case rows::cond::kMatchTool: {  // ItemPredicate: of these items, with these enchantments
                if (c.a != rows::kNone) {
                    const rows::ItemSet& set = rows::kItemSets[c.a];
                    const u16* items = rows::kSetItems + set.first;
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
            case rows::cond::kEntityType:
            case rows::cond::kEntityFlag:
            case rows::cond::kEntityNever:
            case rows::cond::kSlimeSize:
            case rows::cond::kSheep:
            case rows::cond::kFrogVariant:
            case rows::cond::kMainhandEnchanted: {  // EntityPredicate.matches: of nobody, never
                const Who* who = ctx.who[c.n];
                if (!who) return false;
                switch (c.kind) {
                    case rows::cond::kEntityType: {
                        const rows::ItemSet& set = rows::kItemSets[c.a];
                        const u16* types = rows::kSetItems + set.first;
                        return std::binary_search(types, types + set.n, static_cast<u16>(who->type));
                    }
                    case rows::cond::kEntityFlag: return (c.a == 0 ? who->on_fire : who->baby) == (c.b != 0);
                    case rows::cond::kSlimeSize:
                        return who->slime_size >= static_cast<i32>(c.a) &&
                               (c.b == rows::kNone || who->slime_size <= static_cast<i32>(c.b));
                    case rows::cond::kSheep:
                        return (c.a == rows::kNone || who->sheep_color == c.a) && (c.b == 2 || who->sheared == (c.b != 0));
                    case rows::cond::kFrogVariant: return who->frog_variant == c.a;
                    case rows::cond::kMainhandEnchanted: {  // ItemEnchantmentsPredicate: any of the set, at any level
                        if (!who->mainhand) return false;
                        const rows::ItemSet& set = rows::kItemSets[c.a];
                        for (u32 i = 0; i < set.n; ++i)
                            if (who->mainhand->enchantment_level(rows::kSetItems[set.first + i]) > 0) return true;
                        return false;
                    }
                    default: return false;  // kEntityNever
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
                    if (const u32 result = item::smelting(d.item).result; result != 0) {
                        d.item = result;
                        d.count = std::min<i32>(d.count, static_cast<i32>(ItemStack(result, 1).max_stack()));
                    }
                    break;
                }
                case rows::func::kSetPotion: d.potion = static_cast<u16>(f.a); break;
                case rows::func::kOminousAmplifier:  // Mth.nextInt(random, min, max)
                    d.amplifier = static_cast<i16>(f.a >= f.b ? f.a : f.a + next_int(f.b - f.a + 1));
                    break;
                // ApplyExplosionDecay: by a radius no drop here has. And what a block entity that
                // is kept as its tag would give its stack - what a shulker box holds, a banner's
                // patterns - is not read: such a block drops as a plain stack.
                case rows::func::kExplosionDecay:
                case rows::func::kCopyUnread:
                default: break;
            }
        }
    }

    // A stack is made: through the functions it is behind, the nearest first, and out.
    void emit(u32 item) {
        Drop d{item, 1, false};
        for (u32 i = depth; i-- != 0;) apply(d, chain[i].first, chain[i].n);
        if (made < kMaxDrops) out[made++] = d;
    }

    // What LootPoolEntryContainer.expand hands the pool: an entry that can make something, and
    // what it weighs. (An expanded tag is an entry an item.)
    struct Valid {
        u16 entry;
        u16 item;  // of a kTagItems entry
        u8 weight;
    };
    static constexpr u32 kMaxValid = 16;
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
        if (e.kind == rows::entry::kTagItems) {
            for (u32 i = 0; i < e.n && n < kMaxValid; ++i) valid[n++] = {static_cast<u16>(id), rows::kRefs[e.refs + i], e.weight};
            return;
        }
        if (n < kMaxValid) valid[n++] = {static_cast<u16>(id), 0, e.weight};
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
            // (kEmpty: nothing. kDynamic is its block entity's to make - the sherds of a pot: nothing here.)
            default: break;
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

}  // namespace

static_assert(rows::kMaxBlockDrops <= kMaxDrops && rows::kMaxEntityDrops <= kMaxDrops);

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
u32 interact_table(u32 index) { return index < std::size(rows::kInteractTables) ? rows::kInteractTables[index] : 0; }

u32 table_loot(const Context& ctx, u32 table, Drop out[kMaxDrops]) {
    if (!table) return 0;
    Run run{ctx, out};
    run.run(rows::kTables[table]);
    return run.made;
}

}  // namespace loot

// Block.getDrops(state, level, pos, blockEntity, breaker, tool) - or, of a table that is named
// (`interact`), Block.dropFromBlockInteractLootTable: the same questions, another table. The block entity is the one at
// `pos`: asked while it is still there.
void Game::block_drops(BlockState state, BlockPos pos, const ItemStack& tool, bool by_entity, std::vector<ItemStack>& out,
                       u32 interact) {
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
    loot::Drop drops[loot::kMaxDrops];
    const u32 n = interact ? loot::table_loot(ctx, interact, drops) : loot::block_loot(ctx, drops);
    for (u32 i = 0; i < n; ++i) {
        if (drops[i].count <= 0) continue;  // nothing of it (a mushroom block, most times)
        ItemStack stack(drops[i].item, 1);
        if (drops[i].named) name_after_block_entity(stack, pos);
        // LootTable.createStackSplitter: more than a stack holds comes as several.
        const i32 most = static_cast<i32>(stack.max_stack());
        for (i32 left = drops[i].count; left > 0; left -= most)
            out.push_back(stack.with_count(static_cast<u32>(std::min(left, most))));
    }
}

// CopyComponentsFunction of a block entity's CUSTOM_NAME: what a chest, a barrel or a furnace was
// named, onto the stack it drops as.
void Game::name_after_block_entity(ItemStack& stack, BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const u32 kind = world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind;
    const u32 keep = chest_kind(kind)               ? chests_[ref->data].keep
                     : kind == block_kind::kFurnace ? furnaces_[ref->data].keep
                                                    : kNone;
    nbt::Doc doc;
    const nbt::Tag name = kept_entry(keep, "CustomName", doc);
    if (!name) return;
    // A component's value as a patch holds it: the tag in the network form, its type first.
    base::ByteBuf value;
    u8* p = value.reserve(1 + name.bytes().size());
    *p++ = static_cast<u8>(name.type);
    p = std::copy(name.bytes().begin(), name.bytes().end(), p);
    value.commit(p);
    item::PatchBuilder patch;
    patch.set(item::component::kCustomName, {value.data, value.len});
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) stack = ItemStack(stack.item(), stack.count(), id);
}

// LivingEntity.dropAllDeathLoot, of a mob: what its type's loot table gives (dropFromLootTable),
// then what it wears, by chance (Mob.dropCustomDeathLoot) - each as an item where it died
// (Entity.spawnAtLocation). A table asks who died, who did it (DamageSource.getEntity), what hit
// (getDirectEntity), what kind of damage it was, and whether a player's hit is remembered.
//
// The draws are the game's, not a sequence by the world's seed and the table's name
// (RandomSequences): what drops is the table's, which of it this time is not vanilla's.
// What nothing here keeps is as an entity is made: a slime is the smallest, a sheep white and
// unshorn, a frog temperate; nothing rides, nobody leads a raid; a chance to drop is the default's.
void Game::drop_death_loot(u32 row, const entity::DamageSource& source) {
    namespace dmg = gen::damage;
    const u32 np = static_cast<u32>(players_.size());
    if (row < np) return;  // (a player's table is of nothing, and what it carried is Game::drop_all's)
    const entity::Vitals& vitals = vitals_of(row);
    const bool player_killed = vitals.by_player_time > 0;  // "lastHurtByPlayerMemoryTime > 0"
    const u32 killer_player = vitals.by_player ? ents_.resolve(vitals.by_player) : kNone;
    // shouldDropLoot: "!isBaby() && mob_drops" (the rule as it is made)
    if (const entity::Cold* c = ents_.cold(row); c && c->age < 0) return;
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const u32 self = ents_.slot[row];  // (what drops are entities: the row is found again after them)
    const u32 killer = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    const u32 direct = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);

    // ---- dropFromLootTable
    ItemStack held[3];
    loot::Who who[3];
    const auto fill = [&](u32 i, u32 r) -> const loot::Who* {
        if (r == kNone) return nullptr;
        loot::Who& w = who[i];
        w.type = ents_.type[r];
        w.living = living(r);
        const entity::Cold* c = ents_.cold(r);
        w.on_fire = fire_of(r) > 0 && !gen::physics::kEntity[w.type].fire_immune;  // Entity.isOnFire
        w.baby = c && c->age < 0;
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
    ctx.by_player = player_killed && killer_player != kNone;  // LootContextParams.LAST_DAMAGE_PLAYER
    loot::Drop drops[loot::kMaxDrops];
    const u32 n = loot::entity_loot(ctx, drops);
    for (u32 i = 0; i < n; ++i) {
        if (drops[i].count <= 0) continue;
        ItemStack stack(drops[i].item, 1);
        if (drops[i].potion != 0xFFFF || drops[i].amplifier >= 0) {
            item::PatchBuilder patch;
            u8 value[16];                     // (put_varint stores eight bytes, whatever the number's length)
            if (drops[i].potion != 0xFFFF) {  // PotionContents.EMPTY.withPotion: the potion, no colour, no effects, no name
                u8* p = value;
                *p++ = 1;
                p = put_varint(p, drops[i].potion);
                *p++ = 0, *p++ = 0, *p++ = 0;
                patch.set(item::component::kPotionContents, {value, static_cast<usize>(p - value)});
            }
            if (drops[i].amplifier >= 0)
                patch.set(item::component::kOminousBottleAmplifier,
                          {value, static_cast<usize>(put_varint(value, static_cast<u32>(drops[i].amplifier)) - value)});
            item::PatchId id = 0;
            if (patch.build(id) == item::Verdict::kOk) stack = ItemStack(stack.item(), 1, id);
        }
        // LootTable.createStackSplitter, and Entity.spawnAtLocation of each: setDefaultPickUpDelay.
        const i32 most = static_cast<i32>(stack.max_stack());
        for (i32 left = drops[i].count; left > 0; left -= most)
            spawn_item(stack.with_count(static_cast<u32>(std::min(left, most))), x, y, z, 10);
    }

    // ---- Mob.dropCustomDeathLoot: what it holds and wears, each by its chance - if a player did it.
    if ((row = ents_.by_slot(self)) == kNone) return;
    const entity::Cold* cold = ents_.cold(row);
    if (!cold || !player_killed) return;  // ("killedByPlayer || preserve": nothing here is preserved - nothing picks anything up)
    float chance = 0.085f;                // DropChances.DEFAULT_EQUIPMENT_DROP_CHANCE
    if (killer != kNone && killer < np) {  // EnchantmentHelper.processEquipmentDropChance: looting, in a player's main hand
        const ItemStack hand = players_[killer].menu.inv.selected_item();
        if (const u32 lv = hand.enchantment_level(rows::kDropsEnchantment); lv > 0)
            chance = chance + (rows::kDropsBase + rows::kDropsPerLevel * static_cast<float>(lv - 1));
    }
    ItemStack before[item::equip::kCount], now[item::equip::kCount];
    bool changed = false;
    for (u32 slot = 0; slot < item::equip::kCount; ++slot) before[slot] = now[slot] = cold->worn[slot];
    for (u32 slot = 0; slot < item::equip::kCount; ++slot) {  // EquipmentSlot.VALUES, in its order
        ItemStack stack = now[slot];
        if (stack.empty()) continue;
        bool stays = false;
        for (const u16 e : rows::kNeverDrops) stays |= stack.enchantment_level(e) > 0;
        if (stays) continue;
        if (!(random_float() < chance)) continue;
        if (stack.damageable()) {  // "maxDamage - random.nextInt(1 + random.nextInt(Math.max(maxDamage - 3, 1)))"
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
    if (!changed || (row = ents_.by_slot(self)) == kNone) return;
    entity::Cold& c = ents_.make_cold(row);
    for (u32 slot = 0; slot < item::equip::kCount; ++slot) c.worn[slot] = now[slot];
    equipment_changed(row, before, c.worn);  // setItemSlot(slot, ItemStack.EMPTY)
    tracker_.show_equipment(row, c.worn, out_.data());
}

// Block.dropResources: what the table gives is popped out of the block, and then the block's own
// spawnAfterBreak. `by_entity`: there is a breaker (a player's hand; nobody's, of a block that
// breaks by itself).
void Game::drop_resources(BlockState state, BlockPos pos, const ItemStack& tool, bool by_entity) {
    drops_.clear();
    block_drops(state, pos, tool, by_entity, drops_);
    for (ItemStack& stack : drops_) pop_resource(pos, std::move(stack));  // (which drops no block: drops_ is not come back to)
    drops_.clear();
    spawn_after_break(state, pos, tool);
}

// BlockState.spawnAfterBreak, of the classes that have one. (DropExperienceBlock's is experience:
// there are no orbs here.)
void Game::spawn_after_break(BlockState state, BlockPos pos, const ItemStack& tool) {
    if (LIKELY(item::mining_hook_of(world::block_of(state)) != item::mining_hook::kInfested)) return;
    // InfestedBlock: a silverfish comes out, unless the tool keeps it in. (Mob.spawnAnim, the puff
    // of smoke it comes in, is an entity event of an entity nobody was shown yet: not sent.)
    if (item::prevents_infested_spawns(tool) || ents_.size() >= entity::kMaxEntities) return;
    summon(gen::entity_type::kSilverfish, pos.x + 0.5, pos.y, pos.z + 0.5);
}

}  // namespace server
