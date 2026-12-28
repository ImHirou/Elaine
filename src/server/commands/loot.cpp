// SPDX-License-Identifier: GPL-3.0-or-later
// /loot (replace entity <entities> <slot> [<count>] | replace block <targetPos> <slot> [<count>] | insert <targetPos> |
//        give <players> | spawn <targetPos>)
//       (fish <loot_table> <pos> [<tool>|mainhand|offhand] | loot <loot_table> | kill <target> |
//        mine <pos> [<tool>|mainhand|offhand])
// /compute (default | block <computePos> | entity <computeTarget>) (float <provider> [<scale>] | integer <provider>)
//
// LootCommand, ComputeCommand and LootContextSources (26.3). The table is run first, and only then is asked where its stacks go:
// a line whose target there is not has drawn from the table all the same.
#include <algorithm>
#include <cmath>

#include "server/items/loot_level.hpp"
#include "server/items/slots.hpp"

namespace server {

using namespace proto;
using cmd::Invocation;
using item::ItemStack;
using text::Text;

namespace {
Text tr(std::string_view key) { return Text::translatable(key); }
Text block_name(world::BlockState state) {  // Block.getName
    std::string key = "block.";
    key += world::block_name(world::block_of(state));
    std::replace(key.begin(), key.end(), ':', '.');
    return tr(key);
}
}  // namespace

// ---------------------------------------------------------------------------- /loot

bool Game::Tables::drops(Invocation& in, std::vector<ItemStack>& out, std::string& table_id) {
    Game& g = in.game;
    Asked asked(g, kTheLine);
    const LootTable* table = nullptr;
    static const ItemStack kNoTool;
    ItemStack tool;
    // getSourceHandItem, or ItemArgument.getItem(c, "tool").createItemStack(1): asked behind the place.
    const auto held = [&] {
        const bool off = in.has("offhand");
        if (!off && !in.has("mainhand")) {
            if (const cmd::Value* its = in.value("tool")) tool = its->item.stack;
            return true;
        }
        u32 row;
        if (!Arguments::self(in, row)) return false;
        if (!g.living(row)) return in.fail(tr("commands.drop.no_held_items").arg(g.display_name(row))) != 0;
        tool = g.equipment(row, off ? item::equip::kOffhand : item::equip::kMainhand);
        return true;
    };
    DamageSource magic{};
    if (in.has("mine")) {
        BlockPos pos;
        if (!Arguments::loaded_pos(in, "pos", pos) || !held()) return false;
        const world::BlockState state = g.world_.block(pos.x, pos.y, pos.z);
        const u32 jar = jar_table_of_block(world::block_of(state));
        if (jar == kNoTable) return in.fail(tr("commands.drop.no_loot_table.block").arg(block_name(state))) != 0;
        table_id = jar_table_name(jar);
        table = named_loot_table(g.library_.get(), table_id);
        asked.middle_of(pos);
        asked.block(pos, state);
        asked.drops_of_block();
        const u32 who = g.entity_of(in.source);
        asked.who(LootTarget::kThis, who);
        // BeehiveBlock.getDrops: whoever blows hives up has its bees come out angry, here too
        if (UNLIKELY(who != kNone) && world::block_info_of(state).kind == gen::block_kind::kBeehive)
            g.hive_broken_by(pos, state, g.ents_.slot[who]);
        asked.ctx.tool = &tool;
    } else if (in.has("kill")) {
        u32 row;
        if (!Arguments::entity(in, "target", row)) return false;
        const entity::Cold* const own = g.ents_.cold(row);
        const u32 jar = jar_table_of_type(g.ents_.type[row]);
        if (own && !own->death_table.empty())  // Mob.getLootTable
            table_id = own->death_table;
        else if (jar != kNoTable)
            table_id = jar_table_name(jar);
        else
            return in.fail(tr("commands.drop.no_loot_table.entity").arg(g.display_name(row))) != 0;
        table = named_loot_table(g.library_.get(), table_id);
        const u32 killer = g.entity_of(in.source);
        source_of(asked, in.source);
        asked.who(LootTarget::kThis, row);
        asked.who(LootTarget::kAttacker, killer);
        asked.who(LootTarget::kDirectAttacker, killer);
        if (killer < g.players_.size()) asked.who(LootTarget::kAttackingPlayer, killer);
        magic.type = gen::damage::kMagic;  // "target.damageSources().magic()": nobody's
        asked.ctx.damage = &magic;
    } else {
        const cmd::Value& named = *in.value("loot_table");
        if (in.has("fish")) {
            BlockPos pos;
            if (!Arguments::loaded_pos(in, "pos", pos) || !held()) return false;
            asked.middle_of(pos);
            asked.who(LootTarget::kThis, g.entity_of(in.source));
            asked.ctx.tool = &tool;
        } else {
            source_of(asked, in.source);
        }
        table = named.text.empty() ? named.table.get() : named_loot_table(g.library_.get(), named.text);
    }
    if (table) {  // (none of that name any more: LootTable.EMPTY)
        asked.draws_of(*table);
        random_items(*table, asked.ctx, out);
        if (asked.ctx.spent()) return too_much(in) != 0;
        if (wait_for_maps(in, asked)) return false;  // (it is carried out when they are known)
    }
    return true;
}

// What several games are handed: the name of the table, and the stacks.
bool Game::Tables::pack_drops(Invocation& in, std::vector<u8>& out) {
    std::vector<ItemStack> stacks;
    std::string table;
    if (!drops(in, stacks, table)) return false;
    std::vector<u8> packed;
    if (!Slots::pack(stacks, packed))
        return in.fail(Text::literal("These stacks are too much to bring from one dimension to another")) != 0;
    base::ByteBuf buf;
    buf.commit(put_str(buf.reserve(kVarIntMaxBytes + table.size()), table));
    out.assign(buf.data, buf.data + buf.len);
    out.insert(out.end(), packed.begin(), packed.end());
    return true;
}

i32 Game::Tables::loot(Invocation& in) {
    Game& g = in.game;
    std::vector<ItemStack> stacks;
    std::string table;
    if (in.stacks) {
        Reader r(in.stacks->data(), in.stacks->size());
        table = r.str(32767);
        Slots::unpack({r.p, r.remaining()}, stacks);
    } else if (!drops(in, stacks, table)) {
        return 0;
    }
    // CommandResponseTracker: each stack that went somewhere, as often as it did.
    u32 tracked = 0;
    const ItemStack* only = nullptr;
    static const ItemStack kNothing;
    const auto track = [&](const ItemStack& s) {
        if (tracked++ == 0) only = &s;
    };
    const auto nth = [&](usize i) -> const ItemStack& { return i < stacks.size() ? stacks[i] : kNothing; };
    const i32 count = in.integer("count", static_cast<i32>(stacks.size()));
    // Putting them somewhere is work too: `n` times each of them - all of it is paid before the first is put.
    const auto afford = [&](usize n, i64 each) {
        return !g.loot_work_ || g.loot_work_->pay(static_cast<i64>(n * stacks.size()) * each) || too_much(in) != 0;
    };
    if (in.has("give")) {
        std::vector<u32> slots;
        if (!Arguments::players(in, "players", slots) || !afford(slots.size(), 4)) return 0;
        u64 heavy = 0;
        for (const ItemStack& drop : stacks) heavy += item::heavy_bytes(drop);
        if (UNLIKELY(heavy != 0))
            for (const u32 slot : slots) {  // (as `/give`: Game::may_carry, before anybody is given anything)
                const Player& p = g.players_[g.ents_.by_slot(slot)];
                if (carried_heavy(p) + heavy > kHeavyCarried)
                    return in.fail(Text::literal(p.name + " cannot carry that much data in items on this server"));
            }
        for (const ItemStack& drop : stacks)
            for (const u32 slot : slots) {
                const u32 pi = g.ents_.by_slot(slot);
                ItemStack copy = drop;  // (what does not fit is gone)
                if (copy.empty() || !g.players_[pi].menu.inv.add(-1, copy, g.players_[pi].instabuild())) continue;
                g.touch_inventory(pi);
                track(drop);
            }
    } else if (in.has("entity")) {
        std::vector<u32> slots;
        if (!Arguments::entities(in, "entities", slots)) return 0;
        const i32 first = in.integer("slot");
        for (const u32 slot : slots) {
            Slots::OfEntity its(g, slot);
            // (`count` is any int: behind the last slot anybody has there is none.)
            for (i32 i = 0; i < count && first + i < 2048; ++i)
                if (its.has(first + i) && its.set(first + i, nth(static_cast<usize>(i)))) track(nth(static_cast<usize>(i)));
            if (const u32 row = g.ents_.by_slot(slot); row < g.players_.size())
                g.tell_menu(row);  // containerMenu.broadcastChanges
        }
    } else if (in.has("spawn")) {
        double at[3];
        Arguments::position(in, "targetPos", at);
        if (!afford(1, 16)) return 0;
        for (const ItemStack& drop : stacks) {
            // (An item that is nothing is gone with its first tick.)
            if (!drop.empty()) g.spawn_item(drop, at[0], at[1], at[2], 10);
            track(drop);
        }
    } else {
        BlockPos pos;
        if (!Arguments::loaded_pos(in, "targetPos", pos) || !Arguments::container(in, pos)) return 0;
        Slots::OfBlock its(g, pos);
        if (in.has("insert")) {
            if (!afford(1, 16)) return 0;
            for (const ItemStack& drop : stacks) {  // distributeToContainer
                ItemStack left = drop;
                bool changed = false;
                for (i32 i = 0; its.has(i) && !left.empty(); ++i) {
                    if (!its.takes(i, left)) continue;
                    ItemStack there = its.get(i);
                    if (there.empty()) {
                        its.set(i, std::move(left));
                        changed = true;
                        break;
                    }
                    if (there.count() > there.max_stack() || !item::same_item_same_components(there, left)) continue;
                    // ("changed = true" of one that is full as well: "space" is nought, then, and nothing moves)
                    changed = true;
                    const u32 n = std::min(left.count(), left.max_stack() - there.count());
                    if (n == 0) continue;
                    its.set(i, there.with_count(there.count() + n));
                    left = left.with_count(left.count() - n);
                }
                if (changed) track(drop);
            }
        } else {
            const i32 first = in.integer("slot");
            if (!its.has(first)) return in.fail(tr("commands.item.target.no_such_slot").arg(first));
            for (i32 i = 0; i < count && its.has(first + i); ++i) {
                // (Vanilla goes on behind the last slot, where setItem of most containers throws: here the line ends there.)
                const ItemStack& drop = nth(static_cast<usize>(i));
                if (!its.takes(first + i, drop)) continue;
                its.set(first + i, drop);
                track(drop);
            }
        }
    }
    const bool with_table = in.has("mine") || in.has("kill");
    Text single;
    if (only) {
        single = tr(with_table ? "commands.drop.success.single_with_table" : "commands.drop.success.single");
        single.arg(static_cast<i32>(only->count())).arg(item_display_name(*only));
        if (with_table) single.arg(table);
    }
    return Arguments::say(in, tracked, std::move(single),
                          with_table ? "commands.drop.success.multiple_with_table" : "commands.drop.success.multiple",
                          with_table ? &table : nullptr);
}

// ---------------------------------------------------------------------------- /compute

// LootContextSources: `default`, `block <computePos>`, `entity <computeTarget>`. (By its arguments: a line of /data has words of
// that name of its own.)
bool Game::Tables::compute_from(Invocation& in, Asked& asked) {
    Game& g = in.game;
    source_of(asked, in.source);
    if (in.value("computePos")) {
        BlockPos pos;
        if (!Arguments::loaded_pos(in, "computePos", pos)) return false;
        asked.block(pos, g.world_.block(pos.x, pos.y, pos.z));
    } else if (in.value("computeTarget")) {
        u32 row;
        if (!Arguments::entity(in, "computeTarget", row)) return false;
        asked.who(LootTarget::kTargetEntity, row);
    }
    return true;
}

// DataCommands.decorateModification, "compute": "IntTag.valueOf(provider.value().getInt(lootContext))", or a FloatTag of getFloat
// - which are nought where /compute says that there is no such number.
bool Game::Tables::computed(Invocation& in, base::ByteBuf& out) {
    Asked asked(in.game, kTheLine);
    if (!compute_from(in, asked)) return false;
    const cmd::Value& written = *in.value("provider");
    nbt::Writer w(out);
    if (written.type == cmd::Type::kIntProvider)
        w.root(nbt::kInt), w.put_int(int_of(*written.provider, asked.ctx));
    else
        w.root(nbt::kFloat), w.put_float(float_of(*written.provider, asked.ctx));
    return !asked.ctx.spent() || too_much(in) != 0;
}

i32 Game::Tables::compute(Invocation& in) {
    Asked asked(in.game, kTheLine);
    if (!compute_from(in, asked)) return 0;
    const cmd::Value& written = *in.value("provider");
    const std::string& id = written.text;
    const LootNumber& number = *written.provider;
    // (As ComputeCommand has them: its language file calls them `command.compute...`, so a client shows the keys.)
    const std::string of = id.empty() ? "commands.compute.result.unnamed." : "commands.compute.result.named.";
    const auto say = [&](std::string_view how) {
        Text t = tr(of + std::string(how));
        if (!id.empty()) t.arg(id);
        return t;
    };
    std::string why;
    i32 result = 0;
    if (in.has("integer")) {
        const bool is = int_unsafe(number, asked.ctx, result, &why);
        if (asked.ctx.spent()) return too_much(in);
        if (!is) return in.fail(say("invalid").arg(why));  // an ArithmeticException
        in.success(say("exact").arg(result), false);
        return result;
    }
    float original = 0.0f;
    const bool is = float_unsafe(number, asked.ctx, original, &why);
    if (asked.ctx.spent()) return too_much(in);
    if (is && !std::isfinite(original)) why = std::isnan(original) ? "NaN" : original < 0 ? "-Infinity" : "Infinity";
    if (!why.empty()) return in.fail(say("invalid").arg(why));
    const float scale = in.value("scale") ? static_cast<float>(in.number("scale")) : 1.0f;
    result = floor_int(static_cast<double>(original * scale));
    if (static_cast<float>(result) == original)
        in.success(say("exact").arg(result), false);
    else
        in.success(say("rounded").arg(original).arg(result), false);
    return result;
}

}  // namespace server
