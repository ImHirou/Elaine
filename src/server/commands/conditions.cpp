// SPDX-License-Identifier: GPL-3.0-or-later
// What `/execute if` and `unless` ask (ExecuteCommand.addConditionals): in front of a line, of all its sources at once - who goes
// on -, or as all there is to it, of one, who is told (server/commands/run.hpp).
//
// A condition is a fork: what is wrong with it - a place that is not loaded, an objective there is not - is told to nobody, and
// neither `if` nor `unless` lets that source go on. Where it is all there is to a line it is a command like any other, and says
// so.
#include <algorithm>
#include <utility>

#include "proto/gen/current.hpp"
#include "server/commands/land.hpp"
#include "server/commands/run.hpp"
#include "server/commands/stopwatches.hpp"
#include "server/dimensions.hpp"
#include "server/items/loot_level.hpp"
#include "server/items/slots.hpp"
#include "server/records/scores.hpp"
#include "server/shared.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using cmd::Stage;
using proto::BlockPos;
using proto::floor_int;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

constexpr i64 kMostTested = 32768;  // ExecuteCommand.MAX_TEST_AREA

// The two tags say the same, but for where each is: "sourceBlockEntity.components().equals(...)" and the same of what either
// saves with saveCustomOnly.
bool same_but_for_the_place(nbt::Tag a, nbt::Tag b) {
    const auto place = [](std::string_view name) { return name == "x" || name == "y" || name == "z"; };
    u32 of_a = 0, of_b = 0;
    for (const nbt::Tag t : b.entries()) of_b += !place(t.name());
    for (const nbt::Tag t : a.entries()) {
        if (place(t.name())) continue;
        ++of_a;
        const nbt::Tag other = b.get(t.name());
        if (!other || !nbt::equal(t, other)) return false;
    }
    return of_a == of_b;
}

}  // namespace

// ---------------------------------------------------------------------------- in the game of the level

// Of one source that is in this game's level - or what a stage does there: `positioned over`, `summon`, which change it.
Game::Run::Answer Game::Run::here(Game& g, const KeptLine::Part& part, cmd::Source& s, Text* why, i32& count) {
    const auto is = [](bool yes) { return yes ? Answer::kYes : Answer::kNo; };
    const auto wrong = [&](auto&&... what) {
        if (why) *why = Text(std::forward<decltype(what)>(what)...);
        return Answer::kWrong;
    };
    // BlockPosArgument.getBlockPos, getLoadedBlockPos
    const auto place = [&](u32 i) {
        double at[3];
        position(g, s, part.v[i]->coords, at);
        return BlockPos{floor_int(at[0]), floor_int(at[1]), floor_int(at[2])};
    };
    const auto loaded = [&](u32 i, BlockPos& at) {
        at = place(i);
        const char* const no = Land::not_loaded(g, at);
        if (no) wrong(tr(no));
        return no == nullptr;
    };
    BlockPos at;
    switch (part.stage) {
        case Stage::kIfBlock:
            if (!loaded(0, at)) return Answer::kWrong;
            return is(Land::matches(g, part.v[1]->block, at, g.world_.block(at.x, at.y, at.z)));
        case Stage::kIfBiome: {
            if (!loaded(0, at)) return Answer::kWrong;
            const u32 biome = g.biome_at(at.x, at.y, at.z);
            return is(biome >> 6 < part.set.size() && (part.set[biome >> 6] >> (biome & 63) & 1));
        }
        case Stage::kIfLoaded: return is(g.ticks_entities_at(place(0)));  // isChunkLoaded
        case Stage::kIfBlocks: {
            BlockPos start, end, to;
            if (!loaded(0, start) || !loaded(1, end) || !loaded(2, to)) return Answer::kWrong;
            return regions(g, start, end, to, part.which != 0, why, count);
        }
        case Stage::kIfPredicate: return is(Tables::holds(g, *part.v[0]->condition, s));  // checkCustomPredicate
        case Stage::kIfData: {                                                            // BlockDataAccessor
            if (!loaded(0, at)) return Answer::kWrong;
            if (!g.block_entity_at(at)) return wrong(tr("commands.data.block.invalid"));
            DataTarget target;
            target.kind = DataTarget::kBlock;
            target.pos = at;
            DataRead read;
            Text no;
            if (!DataAccess::read(g, target, &part.v[1]->path, DataAccess::Want::kSize, read, no)) return wrong(std::move(no));
            count = static_cast<i32>(read.count);
            return is(count > 0);
        }
        case Stage::kIfItems:
        case Stage::kIfSlots: {  // BlockItemAccessor
            if (!loaded(0, at)) return Answer::kWrong;
            Slots::OfBlock its(g, at);
            switch (its.look()) {
                case Slots::OfBlock::kContainer: break;
                case Slots::OfBlock::kPending:
                    return wrong(
                        Text::literal("What lies in there is not known yet: a map in it leads to a place that is looked for"));
                default: return wrong(tr("commands.item.source.not_a_container").arg(at.x).arg(at.y).arg(at.z));
            }
            count = 0;
            return count_slots(g, part, its, s, why, count) ? is(count > 0) : Answer::kWrong;
        }
        case Stage::kPositionedOver: {
            const i32 x = floor_int(s.x), z = floor_int(s.z);
            const world::Chunk* const c = g.world_.find(x >> 4, z >> 4);
            if (!c) return wrong(tr("argument.pos.unloaded"));
            s.y = height(g, *c, static_cast<u32>(part.v[0]->integer), x, z);
            return Answer::kYes;
        }
        case Stage::kSummon: {
            u32 slot;
            Text no;
            const double where[3] = {s.x, s.y, s.z};
            const cmd::Value& what = *part.v[0];
            if (!summon(g, static_cast<u32>(what.integer), what.text, where, {}, slot, no)) return wrong(std::move(no));
            const u32 row = g.ents_.by_slot(slot);
            if (row == kNone) return wrong(tr("commands.summon.failed"));
            with_entity(s, whom_at(g, row, 0));
            return Answer::kYes;
        }
        default: return Answer::kWrong;
    }
}

// ServerLevel.getHeight, of a column whose chunk is here: the first block above whatever stops there.
i32 Game::Run::height(const Game& g, const world::Chunk& c, u32 kind, i32 x, i32 z) {
    static_assert(cmd::kHeightmaps[0] == "world_surface" && cmd::kHeightmaps[2] == "motion_blocking" &&
                  cmd::kHeightmaps[3] == "motion_blocking_no_leaves");
    const u32 column = static_cast<u32>((x & 15) + (z & 15) * 16);
    const i32 bottom = g.world_.min_y();
    switch (kind) {
        case 0: return bottom + static_cast<i32>(c.world_surface_at(column));
        case 2: return bottom + static_cast<i32>(c.motion_blocking_at(column));
        case 3: return bottom + static_cast<i32>(c.motion_blocking_no_leaves_at(column));
        default: break;
    }
    // OCEAN_FLOOR, which no client is sent and nothing else here asks: "state.is(BlockTags.BLOCKS_MOTION_IN_HEIGHTMAP)", which is
    // what stops MOTION_BLOCKING as well, or a fluid does - so it is no higher than that.
    Run& own = *g.run_;
    if (const u32 edition = own.lines.edition(); UNLIKELY(own.stops_of_ != edition)) {
        std::vector<u16> members;
        cmd::tag_members("minecraft:block", "minecraft:blocks_motion_in_heightmap", members);
        own.stops_.assign(usize{1} << 16, false);
        for (const u16 block : members) own.stops_[block] = true;
        own.stops_of_ = edition;
    }
    i32 y = bottom + static_cast<i32>(c.motion_blocking_at(column));
    while (y > bottom && !own.stops_[static_cast<u16>(world::block_of(g.world_.block(x, y - 1, z)))]) --y;
    return y;
}

// checkRegions: the same blocks in both, the state and what is in it. How many (`count`: `masked` counts no air), or no.
Game::Run::Answer Game::Run::regions(Game& g, BlockPos start, BlockPos end, BlockPos to, bool masked, Text* why, i32& count) {
    const BlockPos lo{std::min(start.x, end.x), std::min(start.y, end.y), std::min(start.z, end.z)};
    const BlockPos hi{std::max(start.x, end.x), std::max(start.y, end.y), std::max(start.z, end.z)};
    const i64 area = i64{hi.x - lo.x + 1} * (hi.y - lo.y + 1) * (hi.z - lo.z + 1);
    if (area > kMostTested) {
        if (why) *why = tr("commands.execute.blocks.toobig").arg(static_cast<i32>(kMostTested)).arg_long(area);
        return Answer::kWrong;
    }
    // (Level.getBlockState loads the chunk it comes to: of the three corners each is here, of what lies between them nobody has
    // asked. So a chunk that is not here is waited for where the walk comes to it - and it ends at the first block that differs.)
    const i32 dx = to.x - lo.x, dy = to.y - lo.y, dz = to.z - lo.z;
    BlockPos at[2] = {{INT32_MIN, 0, 0}, {INT32_MIN, 0, 0}};  // the chunk that each of the two is in
    const auto block = [&](u32 which, i32 x, i32 y, i32 z) {
        const i32 cx = x >> 4, cz = z >> 4;
        if (UNLIKELY(at[which].x != cx || at[which].z != cz)) {
            if (!g.world_.find(cx, cz)) g.world_.load(cx, cz), g.read_brought();
            at[which] = {cx, 0, cz};
        }
        return g.world_.block(x, y, z);
    };
    const i32 bottom = g.world_.min_y(), top = g.world_.max_y();
    base::ByteBuf saved[2];
    nbt::Doc docs[2];
    count = 0;
    for (i32 z = lo.z; z <= hi.z; ++z) {
        for (i32 y = lo.y; y <= hi.y; ++y) {
            for (i32 x = lo.x; x <= hi.x; ++x) {
                const world::BlockState state = block(0, x, y, z);
                if (masked && state == world::kAir) continue;  // "sourceBlock.is(Blocks.AIR)": of the three airs this one
                // (Level.getBlockState: above and below the world there is VOID_AIR, which is no other's equal)
                if (y + dy < bottom || y + dy > top || state != block(1, x + dx, y + dy, z + dz)) return Answer::kNo;
                // (Where neither has one yet that should, both would be as their block makes them. The block is the same: so is
                // their type.)
                if ((world::flags_of(state) & world::state::kBlockEntity) &&
                    (g.world_.block_entity(x, y, z) || g.world_.block_entity(x + dx, y + dy, z + dz))) {
                    if (!g.block_entity_at({x, y, z}) || !g.block_entity_at({x + dx, y + dy, z + dz})) return Answer::kNo;
                    saved[0].clear(), saved[1].clear();
                    const Saved is[2] = {g.save_block_entity(x, y, z, saved[0]),
                                         g.save_block_entity(x + dx, y + dy, z + dz, saved[1])};
                    // (Of one that a world was generated with and that no class here reads nobody knows what is in it: `/data`
                    // refuses it too.)
                    if (UNLIKELY(is[0] == Saved::kUnknown || is[1] == Saved::kUnknown)) {
                        if (why) *why = Text::literal("What a block entity there holds is not known to this server yet");
                        return Answer::kWrong;
                    }
                    if (is[0] != is[1]) return Answer::kNo;
                    if (is[0] == Saved::kOk) {
                        for (u32 i = 0; i < 2; ++i)
                            if (docs[i].parse({saved[i].data, saved[i].len}, nbt::Form::kNameless, nbt::kTrusted) !=
                                nbt::Error::kNone)
                                return Answer::kNo;
                        if (!same_but_for_the_place(docs[0].root(), docs[1].root())) return Answer::kNo;
                    }
                }
                ++count;
            }
        }
    }
    return Answer::kYes;
}

// countItems, countSlots of one that has slots - "itemCopies().filter(predicate).mapToInt(ItemStack::getCount).sum()", "size()" -
// added to `count`. False: a slot source asks for those of who runs the line, who is not here.
bool Game::Run::count_slots(Game& g, const KeptLine::Part& part, SlotHolder& of, const cmd::Source& s, Text* why, i32& count) {
    const SlotSource& slots = *part.v[1]->slots;
    u32 self = kNone;
    if (slots.asks_who_runs_it(g.library_.get()) && s.entity != 0) {
        if (g.elsewhere(s)) {
            if (why) *why = Text::literal("The slots of who runs this are not reached from another dimension");
            return false;
        }
        if (const u32 row = g.entity_of(s); row != kNone) self = g.ents_.slot[row];
    }
    Slots::OfEntity runs(g, self);
    std::vector<ItemStack> copies;
    SlotCollection(slots, SlotOwners{g.library_.get(), &of, self != kNone ? &runs : nullptr, {}, nullptr, g.loot_work_})
        .copies(copies);
    if (part.stage == Stage::kIfSlots) {
        count = java_add(count, static_cast<i32>(copies.size()));
        return true;
    }
    for (const ItemStack& stack : copies)
        if (part.v[2]->item.test(stack)) count = java_add(count, stack.count());
    return true;
}

// ---------------------------------------------------------------------------- in the games of those a condition is about

// `if data entity`, `if items entity`, `if slots entity`: of so many that are in one dimension, there.
struct Game::Run::OfThem {
    const KeptLine::Part* part;
    LineName line;
    u32 stage;
    const Game* asks;
    std::span<const Runner> who;
    std::span<const Whom> them;
    i32* counts;  // of each; less than nought: something is wrong
    Text* why;
    bool goes_on;  // though the server stops
};
void Game::Run::of_them_there(Game& g, OfThem& ask) {
    const KeptLine::Part* part = ask.part;
    KeptLines::Line own;
    if (UNLIKELY(&g != ask.asks)) {
        own = g.run_->lines.find(ask.line);
        if (!own || ask.stage > own->parts.size()) return;
        part = ask.stage < own->parts.size() ? &own->parts[ask.stage] : &own->last;
    }
    for (usize i = 0; i < ask.them.size(); ++i) {
        if (enough(g, ask.goes_on)) return;
        const u32 row = g.ents_.resolve(ask.them[i].entity);
        if (row == kNone) continue;
        const u32 slot = g.ents_.slot[row];
        i32 count = 0;
        if (part->stage == Stage::kIfData) {
            DataTarget target;
            target.kind = DataTarget::kEntity;
            target.slot = slot;
            DataRead read;
            Text no;
            if (!DataAccess::read(g, target, &part->v[1]->path, DataAccess::Want::kSize, read, no)) {
                if (ask.why) *ask.why = std::move(no);
                continue;
            }
            count = static_cast<i32>(read.count);
        } else {
            Slots::OfEntity its(g, slot);
            if (!count_slots(g, *part, its, ask.who[ask.them[i].of].source, ask.why, count)) continue;
        }
        ask.counts[i] = count;
    }
}
// (In lots, for `who` may each name all there are: of the next so many as keep what they name to some thousands.)
void Game::Run::ask_them(const KeptLines::Line& line, u32 stage, std::span<Runner> who, Text* why, i32* count) {
    constexpr usize kAtOnce = 16384;
    for (usize first = 0, lot = kAtOnce / (g.ents_.size() + 1) + 1; first < who.size() && !enough(g, last);) {
        const std::span<Runner> part = who.subspan(first, std::min(lot, who.size() - first));
        ask_some(line, stage, part, answers_.data() + first, why, count);
        first += part.size();
        lot = std::clamp<usize>(kAtOnce * part.size() / (found_.size() + 1), 1, kAtOnce);
    }
}
void Game::Run::ask_some(const KeptLines::Line& line, u32 stage, std::span<Runner> who, Answer* answers, Text* why, i32* count) {
    const KeptLine::Part& part = stage < line->parts.size() ? line->parts[stage] : line->last;
    whom(part.v[0]->selector, who, queue.kMostQueued, found_);
    counts_.assign(found_.size(), -1);
    for (usize i = 0, end; i < found_.size(); i = end) {
        for (end = i + 1; end < found_.size() && found_[end].game == found_[i].game;) ++end;
        OfThem ask{&part, line->name, stage, &g, who, {found_.data() + i, end - i}, counts_.data() + i, why, last};
        if (UNLIKELY(!g.have(found_[i].game, &of_them_there, ask)) && why)
            *why = Text::literal("That dimension does not tick: nothing is known of it");
    }
    const bool one = part.stage == Stage::kIfData;  // EntityArgument.getEntity, and getEntities
    usize i = 0;
    for (u32 k = 0; k < who.size(); ++k) {
        const usize first = i;
        i32 sum = 0;
        bool good = true;
        for (; i < found_.size() && found_[i].of == k; ++i) good &= counts_[i] >= 0, sum = java_add(sum, counts_[i]);
        if (i == first || (one && i - first > 1)) {
            good = false;
            if (why) *why = tr(i == first ? "argument.entity.notfound.entity" : "argument.entity.toomany");
        }
        answers[k] = !good ? Answer::kWrong : sum > 0 ? Answer::kYes : Answer::kNo;
        if (count) *count = sum;
    }
}

// ---------------------------------------------------------------------------- the scores

// checkScore: of whose names are known, all of them under one hold of the scoreboard.
void Game::Run::ask_scores(const KeptLine::Part& part, std::span<const Runner> who, Text* why) {
    const bool two = part.stage == Stage::kIfScore;
    const u32 names = two ? 2 : 1;
    names_.clear();
    name_ends_.clear();
    const Text* nobody[2] = {};
    for (u32 k = 0; k < who.size(); ++k) {
        for (u32 i = 0; i < names; ++i) {
            nobody[i] = score_names(*part.v[i * 2], who[k].source, false, true, names_, name_ends_);
            if (nobody[i]) name_ends_.push_back(~0u);
        }
    }
    const auto name = [&](usize i) {
        // (An end that is none takes no letters: what is behind the last that is one.)
        u32 from = 0;
        for (usize b = i; b-- > 0;)
            if (name_ends_[b] != ~0u) {
                from = name_ends_[b];
                break;
            }
        return std::string_view(names_).substr(from, name_ends_[i] - from);
    };
    const Scoreboard::Held held(g.scoreboard());
    const Objective* const of[2] = {held.objective(part.v[1]->text), two ? held.objective(part.v[3]->text) : nullptr};
    for (u32 k = 0; k < who.size(); ++k) {
        const usize at = usize{k} * names;
        Answer& is = answers_[k];
        bool good = true;
        for (u32 i = 0; i < names && good; ++i) {
            good = name_ends_[at + i] != ~0u && of[i];
            if (good || !why) continue;
            *why = name_ends_[at + i] == ~0u ? *nobody[i] : tr("arguments.objective.notFound").arg(part.v[i * 2 + 1]->text);
        }
        if (!good) continue;
        const Score* const a = held.score(name(at), *of[0]);
        if (!two) {
            is = a && part.v[2]->range.matches(a->value) ? Answer::kYes : Answer::kNo;
            continue;
        }
        const Score* const b = a ? held.score(name(at + 1), *of[1]) : nullptr;
        bool yes = false;
        if (b) {
            switch (static_cast<cmd::Compare>(part.which)) {
                case cmd::Compare::kEqual: yes = a->value == b->value; break;
                case cmd::Compare::kLess: yes = a->value < b->value; break;
                case cmd::Compare::kLessOrEqual: yes = a->value <= b->value; break;
                case cmd::Compare::kGreater: yes = a->value > b->value; break;
                case cmd::Compare::kGreaterOrEqual: yes = a->value >= b->value; break;
            }
        }
        is = yes ? Answer::kYes : Answer::kNo;
    }
}

// ---------------------------------------------------------------------------- a condition

void Game::Run::consider(const KeptLines::Line& line, u32 stage, std::span<Runner> who, Text* why, i32* count) {
    const KeptLine::Part& part = stage < line->parts.size() ? line->parts[stage] : line->last;
    answers_.assign(who.size(), Answer::kWrong);
    const auto all = [&](Answer is) { std::fill(answers_.begin(), answers_.end(), is); };
    const auto is = [](bool yes) { return yes ? Answer::kYes : Answer::kNo; };
    switch (part.stage) {
        case Stage::kIfDimension: {
            const u32 d = g.there_.named(part.v[0]->text);
            if (d == kNoDimension) {
                if (why) *why = tr("argument.dimension.invalid").arg(part.v[0]->text);
                break;
            }
            for (usize k = 0; k < who.size(); ++k) answers_[k] = is(who[k].source.dimension == d);
            break;
        }
        case Stage::kIfScore:
        case Stage::kIfScoreIn: ask_scores(part, who, why); break;
        case Stage::kIfEntity:
            if (!count) {
                anybody(part.v[0]->selector, who);
                break;
            }
            whom(part.v[0]->selector, who, queue.kMostQueued, found_);  // (of one)
            *count = static_cast<i32>(found_.size());
            all(is(!found_.empty()));
            break;
        case Stage::kIfStopwatch: {
            const std::optional<double> elapsed = g.shared_.stopwatches().elapsed(part.v[0]->text);
            if (elapsed)
                all(is(part.v[1]->range.matches(*elapsed)));
            else if (why)
                *why = tr("commands.stopwatch.does_not_exist").arg(part.v[0]->text);
            break;
        }
        case Stage::kIfData:
            if (part.v[0]->type == cmd::Type::kEntity) {
                ask_them(line, stage, who, why, count);
            } else if (part.v[0]->type == cmd::Type::kBlockPos) {
                ask_levels(line, stage, who, why, count);
            } else {  // (a storage is the same to all of them)
                DataTarget target;
                target.kind = DataTarget::kStorage;
                target.storage = part.v[0]->text;
                DataRead read;
                Text no;
                if (!DataAccess::read(g, target, &part.v[1]->path, DataAccess::Want::kSize, read, no)) {
                    if (why) *why = std::move(no);
                    break;
                }
                if (count) *count = static_cast<i32>(read.count);
                all(is(read.count > 0));
            }
            break;
        case Stage::kIfItems:
        case Stage::kIfSlots:
            if (part.v[0]->type == cmd::Type::kEntities)
                ask_them(line, stage, who, why, count);
            else
                ask_levels(line, stage, who, why, count);
            break;
        default: ask_levels(line, stage, who, why, count); break;
    }
    if (UNLIKELY(Tables::come_to_an_end(g))) {  // (what was not asked to the end is so neither for `if` nor for `unless`)
        all(Answer::kWrong);
        if (why) *why = Text::literal(Tables::kTooMuch), g.loot_work_->told = true;
    }
}

// addConditional's fork: "expect(c, expected, predicate.test(c))".
void Game::Run::filter(const KeptLines::Line& line, u32 stage, std::vector<Runner>& who) {
    consider(line, stage, who, nullptr, nullptr);
    const Answer wanted = line->parts[stage].wanted ? Answer::kYes : Answer::kNo;
    usize kept = 0;
    for (usize k = 0; k < who.size(); ++k) {
        if (answers_[k] != wanted) continue;
        if (kept != k) who[kept] = std::move(who[k]);
        ++kept;
    }
    who.resize(kept);
}

// ...and its `executes`: addConditional, createNumericConditionalHandler, checkIfRegions and checkUnlessRegions.
run::Came Game::Run::tested(const KeptLines::Line& line, const cmd::Source& source, bool forked) {
    const KeptLine::Part& part = line->last;
    Runner one{source, {}};
    Text why;
    i32 count = 0;
    consider(line, line->stages(), {&one, 1}, forked ? nullptr : &why, &count);
    if (UNLIKELY(put_off)) return {};
    const Answer is = answers_[0];
    const auto no = [&](Text what) {  // (it is a command like any other: said behind its callback)
        if (!forked) fault = std::move(what);
        return run::Came{};
    };
    if (is == Answer::kWrong) return no(std::move(why));
    const bool regions = part.stage == Stage::kIfBlocks;
    const bool counts = part.stage == Stage::kIfEntity || part.stage == Stage::kIfData || part.stage == Stage::kIfItems ||
                        part.stage == Stage::kIfSlots;
    const bool holds = !counts ? (is == Answer::kYes) == part.wanted : part.wanted ? count > 0 : count == 0;
    if (holds) {
        const bool many = part.wanted && (counts || regions);
        if (!source.silent)
            g.command_success(
                source, many ? tr("commands.execute.conditional.pass_count").arg(count) : tr("commands.execute.conditional.pass"),
                false);
        return {true, many ? count : 1};
    }
    if (forked) return {};
    return no(!part.wanted && (counts || regions) ? tr("commands.execute.conditional.fail_count").arg(count)
                                                  : tr("commands.execute.conditional.fail"));
}

}  // namespace server
