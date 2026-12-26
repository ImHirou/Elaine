// SPDX-License-Identifier: GPL-3.0-or-later
// /random: RandomCommand (26.3). A number of a range, told to who asks (`value`) or to everybody (`roll`) - drawn from the
// level's random source, or from a sequence of the world's by its name (RandomSequences: server/shared.hpp), which gives the
// same numbers in every world of a seed and which loot tables draw from too. `reset` begins one anew, or all of them.
#include "server/commands/assorted.hpp"
#include "server/shared.hpp"

namespace server {

using cmd::Invocation;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// resetSequence, resetAllSequences, resetAllSequencesAndSetNewDefaults
i32 reset(Invocation& in, Shared& shared) {
    const SequenceSeeds seeds{in.integer("seed"), in.boolean("includeWorldSeed", true), in.boolean("includeSequenceId", true)};
    const bool given = in.value("seed") != nullptr;
    if (const cmd::Value* sequence = in.value("sequence")) {
        Shared::Held(shared).reset_sequence(sequence->text, given ? &seeds : nullptr);
        in.success(tr("commands.random.reset.success").arg(Text::literal(sequence->text)), false);
        return 1;
    }
    u32 count;
    {
        Shared::Held held(shared);
        if (given) held.set_sequence_seeds(seeds);
        count = held.clear_sequences();
    }
    in.success(tr("commands.random.reset.all.success").arg(count), false);
    return static_cast<i32>(count);
}

}  // namespace

i32 Game::Assorted::random(Invocation& in, const Text& by) {
    Game& g = in.game;
    if (in.has("reset")) return reset(in, g.shared_);
    const cmd::Range& range = in.value("range")->range;
    const i32 min = range.has_min ? static_cast<i32>(range.min) : INT32_MIN;
    const i32 max = range.has_max ? static_cast<i32>(range.max) : INT32_MAX;
    const cmd::Value* const sequence = in.value("sequence");
    // (A sequence is there from here on, whatever is wrong with the range: getRandomSequence comes first.)
    if (sequence) Shared::Held(g.shared_).sequence(sequence->text);
    const i64 span = i64{max} - min;
    if (span == 0) return in.fail(tr("commands.random.error.range_too_small"));
    if (span >= INT32_MAX) return in.fail(tr("commands.random.error.range_too_large"));
    const i32 bound = static_cast<i32>(span + 1);  // Mth.randomBetweenInclusive
    i32 value;
    if (sequence) {
        Shared::Held held(g.shared_);
        RandomSequence& its = held.sequence(sequence->text);
        worldgen::XoroshiroRandom source(its.lo, its.hi);
        value = source.next_int(bound) + min;
        its.lo = source.lo, its.hi = source.hi;
    } else {
        value = static_cast<i32>(g.random_int(static_cast<u32>(bound))) + min;
    }
    if (in.has("roll"))
        g.broadcast_system(tr("commands.random.roll").arg(by).arg(value).arg(min).arg(max));
    else
        in.success(tr("commands.random.sample.success").arg(value), false);
    return value;
}

}  // namespace server
