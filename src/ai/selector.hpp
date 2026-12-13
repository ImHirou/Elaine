// SPDX-License-Identifier: GPL-3.0-or-later
// GoalSelector (net.minecraft.world.entity.ai.goal, 26.3), method for method, over rows: which of a mob's
// goals run. docs/conventions/mob-ai.md, "Goals are rows", is the rule of this file.
//
// The rows of a selector are in the order addGoal was called in - the order vanilla walks them in (an
// ObjectLinkedOpenHashSet), not by priority - and a goal is asked whether it can be used last, behind
// everything that costs nothing: that question draws, and a draw skipped or made twice changes how often
// a thing happens.
//
// `Host` is whose goals these are: bool can_use(row), bool can_continue(row), void start(row), void stop(row),
// void tick(row) - each of row i of `rows`.
#pragma once

#include <bit>
#include <span>

#include "ai/mind.hpp"

namespace ai {

// A goal of a selector, as its selector reads it: Goal.getFlags(), WrappedGoal.getPriority(), and whether
// it asks for every tick (requiresUpdateEveryTick), may be interrupted (isInterruptable), or is there and
// never runs (a kind that is not ported).
struct SelectorRow {
    u8 priority;
    u8 flags;
    bool every_tick = false;
    bool interruptable = true;
    bool never = false;
};

// WrappedGoal.stop: a goal that runs is stopped, once.
template <class Host>
ALWAYS_INLINE void selector_stop(u32& running, u32 row, Host& host) {
    if (!(running >> row & 1)) return;
    running &= ~(1u << row);
    host.stop(row);
}

// GoalSelector.tickRunningGoals(forceTickAllRunningGoals)
template <class Host>
ALWAYS_INLINE void selector_tick_running(const u32& running, std::span<const SelectorRow> rows, bool all, Host& host) {
    // (In row order. A goal that stops another while it ticks - none does - would be seen here: `running` is read anew.)
    for (u32 left = running; left; left &= left - 1) {
        const u32 row = static_cast<u32>(std::countr_zero(left));
        if (!(running >> row & 1)) continue;
        if (all || rows[row].every_tick) host.tick(row);
    }
}

// GoalSelector.tick. `locked`: lockedFlags, the row that holds each flag (kNoRow: nobody); `disabled`:
// disabledFlags.
template <class Host>
void selector_tick(u32& running, u8 locked[4], u8 disabled, std::span<const SelectorRow> rows, Host& host) {
    // goalCleanup: what runs and has a flag that is disabled, or cannot go on, stops...
    for (u32 left = running; left; left &= left - 1) {
        const u32 row = static_cast<u32>(std::countr_zero(left));
        if (!(running >> row & 1)) continue;
        if ((rows[row].flags & disabled) || !host.can_continue(row)) selector_stop(running, row, host);
    }
    // ...and a flag whose holder runs no more is free.
    for (u32 f = 0; f < 4; ++f)
        if (locked[f] != kNoRow && !(running >> locked[f] & 1)) locked[f] = kNoRow;
    // goalUpdate: every goal that does not run, in row order - none of its flags disabled, each of them free or
    // held by a goal that may be interrupted and has a greater priority number, and then: can it be used?
    const u32 count = static_cast<u32>(rows.size());
    for (u32 row = 0; row < count; ++row) {
        const SelectorRow& r = rows[row];
        if ((running >> row & 1) || r.never) continue;
        if (r.flags & disabled) continue;
        bool replaceable = true;
        for (u32 f = 0; f < 4 && replaceable; ++f) {
            if (!(r.flags >> f & 1) || locked[f] == kNoRow) continue;  // (NO_GOAL: of the last priority, and gives way)
            const SelectorRow& holder = rows[locked[f]];
            replaceable = holder.interruptable && r.priority < holder.priority;  // WrappedGoal.canBeReplacedBy
        }
        if (!replaceable) continue;
        if (!host.can_use(row)) continue;
        // The holders of its flags stop - one that held two of them once - and it holds them. A flag of a goal
        // that was stopped here and is not taken stays that goal's until the selector next looks.
        for (u32 f = 0; f < 4; ++f) {
            if (!(r.flags >> f & 1)) continue;
            if (locked[f] != kNoRow) selector_stop(running, locked[f], host);
            locked[f] = static_cast<u8>(row);
        }
        running |= 1u << row;
        host.start(row);
    }
    selector_tick_running(running, rows, true, host);
}

// Goal.reducedTickDelay, adjustedTickDelay: a delay counted in selector ticks is half of one counted in ticks,
// for a goal that does not ask for every tick ("Mth.positiveCeilDiv(ticks, 2)").
constexpr i32 reduced_tick_delay(i32 ticks) { return -((-ticks) >> 1); }
constexpr i32 adjusted_tick_delay(i32 ticks, bool every_tick) { return every_tick ? ticks : reduced_tick_delay(ticks); }

}  // namespace ai
