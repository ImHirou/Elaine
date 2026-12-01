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

#include "item/components.hpp"
#include "item/tool.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP

namespace server {

using namespace proto;
using item::ItemStack;
using world::BlockState;
namespace rows = gen::loot;
namespace block_kind = gen::block_kind;

namespace loot {

namespace {

struct Run {
    const Context& ctx;

    float next_float() { return ctx.next_float(ctx.user); }
    i32 next_int(i32 bound) { return static_cast<i32>(ctx.next_int(ctx.user, static_cast<u32>(bound))); }
    u32 level(u32 enchantment) { return ctx.tool->enchantment_level(enchantment); }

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
            default: return false;
        }
    }
    bool test(u32 id) { return test(id, ctx.state, world::block_info_of(ctx.state).first_state); }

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
                    d.count = (f.add ? d.count : 0) + v;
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
                // ApplyExplosionDecay: by a radius no drop here has. And what a block entity that
                // is kept as its tag would give its stack - what a shulker box holds, a banner's
                // patterns - is not read: such a block drops as a plain stack.
                case rows::func::kExplosionDecay:
                case rows::func::kCopyUnread:
                default: break;
            }
        }
    }

    // LootPoolEntryContainer.expand: the entry that is to make the stack; kNone if none will.
    u32 expand(u32 id) {
        const rows::Entry& e = rows::kEntries[id];
        if (!test(e.cond)) return rows::kNone;
        if (e.kind != rows::entry::kAlternatives) return id;
        for (u32 i = 0; i < e.n; ++i)
            if (const u32 got = expand(rows::kRefs[e.refs + i]); got != rows::kNone) return got;
        return rows::kNone;
    }

    u32 run(const rows::Table& table, Drop out[kMaxDrops]) {
        u32 n = 0;
        for (u32 i = 0; i < table.npools; ++i) {
            const rows::Pool& pool = rows::kPools[table.pools + i];
            if (!test(pool.cond)) continue;
            const u32 id = expand(pool.entry);
            // (DynamicLoot is its block entity's to make - the sherds of a pot: nothing here.)
            if (id == rows::kNone || rows::kEntries[id].kind != rows::entry::kItem) continue;
            const rows::Entry& e = rows::kEntries[id];
            Drop d{e.a, 1, false};
            apply(d, e.refs, e.n);
            apply(d, pool.funcs, pool.nfuncs);
            apply(d, table.funcs, table.nfuncs);
            out[n++] = d;
        }
        return n;
    }
};

}  // namespace

static_assert(rows::kMaxPools <= kMaxDrops);

u32 block_loot(const Context& ctx, Drop out[kMaxDrops]) {
    const u32 table = rows::kTableOf[world::block_of(ctx.state)];
    return table ? Run{ctx}.run(rows::kTables[table], out) : 0;
}

}  // namespace loot

// Block.getDrops(state, level, pos, blockEntity, breaker, tool). The block entity is the one at
// `pos`: asked while it is still there.
void Game::block_drops(BlockState state, BlockPos pos, const ItemStack& tool, bool by_entity, std::vector<ItemStack>& out) {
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
    const u32 n = loot::block_loot(ctx, drops);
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
